// This file is part of the ACTS project.
//
// Copyright (C) 2016 CERN for the benefit of the ACTS project
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Acts/Definitions/Algebra.hpp"
#include "Acts/Definitions/TrackParametrization.hpp"
#include "Acts/EventData/BoundTrackParameters.hpp"
#include "Acts/MagneticField/MagneticFieldContext.hpp"
#include "Acts/MagneticField/MagneticFieldProvider.hpp"
#include "Acts/Propagator/Propagator.hpp"
#include "Acts/Propagator/SympyStepper.hpp"
#include "Acts/Surfaces/PerigeeSurface.hpp"
#include "Acts/Utilities/VectorHelpers.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <optional>

namespace ActsExamples::detail {

/// Field of a solenoid with a constant field in the bore and in the coil, and
/// none outside. Positions close to a boundary go to the original provider.
/// The original is compared with the regions at a set of points only, so this
/// is meant for fields described by such regions and not for field maps.
class SolenoidRegionField final : public Acts::MagneticFieldProvider {
 public:
  static constexpr double kRadiusBore = 1160.;
  static constexpr double kRadiusCoil = 1200.;
  static constexpr double kHalfLength = 3000.;
  static constexpr double kMargin = 1.;
  static constexpr double kFar = 1e6;

  SolenoidRegionField(std::shared_ptr<const Acts::MagneticFieldProvider> field,
                      const Acts::MagneticFieldContext& mctx)
      : m_field(std::move(field)) {
    auto cache = m_field->makeCache(mctx);
    const auto at = [&](double r, double phi, double z) {
      auto b = m_field->getField(
          Acts::Vector3(r * std::cos(phi), r * std::sin(phi), z), cache);
      return b.ok() ? *b
                    : Acts::Vector3::Constant(
                          std::numeric_limits<double>::quiet_NaN());
    };
    m_bore = at(0, 0, 0);
    m_coil = at(0.5 * (kRadiusBore + kRadiusCoil), 0, 0);
    // Use the regions only if the original agrees with them, bit for bit, on
    // both sides of every boundary
    m_valid = true;
    const double zIn = kHalfLength - kMargin, zOut = kHalfLength + kMargin;
    for (int i = 0; i < 16; ++i) {
      const double phi = 0.4 * i;
      for (double z : {-zIn, -0.5 * zIn, 0., 0.5 * zIn, zIn}) {
        for (double r : {0., 0.5 * kRadiusBore, kRadiusBore - kMargin}) {
          m_valid = m_valid && at(r, phi, z) == m_bore;
        }
        for (double r : {kRadiusBore + kMargin, kRadiusCoil - kMargin}) {
          m_valid = m_valid && at(r, phi, z) == m_coil;
        }
        for (double r : {kRadiusCoil + kMargin, 3000., 1e4, 1e6}) {
          m_valid = m_valid && at(r, phi, z) == Acts::Vector3::Zero();
        }
      }
      for (double r : {0., 600., 1180., 1300., 1e4}) {
        for (double z : {zOut, 4000., 1e4, 1e6}) {
          m_valid = m_valid && at(r, phi, z) == Acts::Vector3::Zero() &&
                    at(r, phi, -z) == Acts::Vector3::Zero();
        }
      }
    }
  }

  bool valid() const { return m_valid; }

  Cache makeCache(const Acts::MagneticFieldContext& mctx) const override {
    return m_field->makeCache(mctx);
  }

  Acts::Result<Acts::Vector3> getField(const Acts::Vector3& x,
                                       Cache& cache) const override {
    const double r2 = x.x() * x.x() + x.y() * x.y();
    const double z = std::abs(x.z());
    if (z < kHalfLength - kMargin) {
      if (r2 < square(kRadiusBore - kMargin)) {
        return Acts::Result<Acts::Vector3>::success(m_bore);
      }
      if (r2 > square(kRadiusBore + kMargin) &&
          r2 < square(kRadiusCoil - kMargin)) {
        return Acts::Result<Acts::Vector3>::success(m_coil);
      }
    }
    if (z > kHalfLength + kMargin || r2 > square(kRadiusCoil + kMargin)) {
      return Acts::Result<Acts::Vector3>::success(Acts::Vector3::Zero());
    }
    return m_field->getField(x, cache);
  }

  /// True if a straight line from x along u stays in the zero field for ever
  /// and has passed its closest approach to the line along z through ref
  static bool leaves(const Acts::Vector3& x, const Acts::Vector3& u,
                     const Acts::Vector3& ref) {
    const double uT2 = u.x() * u.x() + u.y() * u.y();
    // almost parallel to the axis: no intersection with it is ever found
    if (uT2 < 2e-4) {
      return false;
    }
    // far away, rounding could change the outcome of the intersection
    const double r2 = x.x() * x.x() + x.y() * x.y();
    if (!(r2 < square(kFar) && std::abs(x.z()) < kFar)) {
      return false;
    }
    // the closest approaches to the z axis and to the line are more than
    // kMargin behind
    const double xu = x.x() * u.x() + x.y() * u.y();
    const double xuRef = xu - ref.x() * u.x() - ref.y() * u.y();
    if (!(xu > kMargin * uT2 && xuRef > kMargin * uT2)) {
      return false;
    }
    return r2 > square(kRadiusCoil + kMargin) ||
           (std::abs(x.z()) > kHalfLength + kMargin && x.z() * u.z() >= 0);
  }

 private:
  static constexpr double square(double v) { return v * v; }
  std::shared_ptr<const Acts::MagneticFieldProvider> m_field;
  Acts::Vector3 m_bore, m_coil;
  bool m_valid = false;
};

/// Parameters of a propagated particle at the perigee
struct PerigeeResult {
  double d0 = 0;
  double z0 = 0;
  double phi = 0;
  double theta = 0;
  double qOverP = 0;
  double absoluteMomentum = 0;
  Acts::Vector3 direction = Acts::Vector3::Zero();
};

inline PerigeeResult toPerigeeResult(const Acts::BoundTrackParameters& end) {
  PerigeeResult result;
  result.d0 = end.parameters()[Acts::eBoundLoc0];
  result.z0 = end.parameters()[Acts::eBoundLoc1];
  result.phi = end.parameters()[Acts::eBoundPhi];
  result.theta = end.parameters()[Acts::eBoundTheta];
  result.qOverP = end.parameters()[Acts::eBoundQOverP];
  result.absoluteMomentum = end.absoluteMomentum();
  result.direction = end.direction();
  return result;
}

/// Parameters at the perigee from the result of a propagation, if it has any
template <typename result_t>
std::optional<PerigeeResult> toPerigeeResult(
    const Acts::Result<result_t>& propagated) {
  if (!propagated.ok() || !propagated->endParameters.has_value()) {
    return std::nullopt;
  }
  return toPerigeeResult(*propagated->endParameters);
}

/// Propagate to the perigee surface: the stepping loop of
/// Acts::Propagator<SympyStepper, VoidNavigator> with the aborters
/// SurfaceReached and PathLimitReached, written out for a line along z. The
/// steps are those of SympyStepper::step, with the same step sizes.
///
/// Two things are left out. The line is intersected once per step and not
/// twice. And a particle that has left the field for good is not followed until
/// its coordinates overflow. Its angles can then differ from those of the full
/// propagation in the last bits of the double.
template <typename options_t>
std::optional<PerigeeResult> propagateToPerigee(
    const Acts::Propagator<Acts::SympyStepper>& propagator,
    const Acts::SympyStepper& stepper, const Acts::BoundTrackParameters& start,
    const Acts::PerigeeSurface& surface, const Acts::Vector3& referencePoint,
    const options_t& options, bool solenoidRegions) {
  using namespace Acts;
  constexpr auto kActor = ConstrainedStep::Type::Actor;
  constexpr double kNearLimit = SurfaceReached{}.nearLimit;

  auto state =
      propagator
          .template makeState<options_t, SurfaceReached, PathLimitReached>(
              surface, options);
  auto init = propagator.template initialize<decltype(state), PathLimitReached>(
      state, start);
  if (!init.ok()) {
    return std::nullopt;
  }
  auto& stepping = state.stepping;
  const double pathLimit = std::abs(
      state.options.actorList.template get<PathLimitReached>().internalLimit);
  const double tolerance = state.options.surfaceTolerance;
  const Direction propDir = state.options.direction;
  const Vector3 axis = Vector3::UnitZ();

  enum class Stop { None, Surface, PathLimit, Left };
  const auto check = [&]() {
    const Vector3 pos = stepper.position(stepping);
    const Vector3 dir = propDir * stepper.direction(stepping);

    // About 260 steps lead from here to the overflow. If the step limit could
    // come first, go on as before.
    if (solenoidRegions && state.steps + 400 < state.options.maxSteps &&
        SolenoidRegionField::leaves(pos, dir, referencePoint)) {
      return Stop::Left;
    }

    // LineSurface::intersect, SurfaceReached::checkAbort
    const Vector3 mab = referencePoint - pos;
    const double eaTeb = dir.dot(axis);
    const double denom = 1 - eaTeb * eaTeb;
    if (!(std::abs(denom) < std::abs(tolerance))) {
      const double u = (mab.dot(dir) - mab.dot(axis) * eaTeb) / denom;
      if (!(std::abs(u) > std::abs(tolerance))) {
        return Stop::Surface;
      }
      if (u > kNearLimit &&
          u < std::numeric_limits<double>::max() + s_onSurfaceTolerance) {
        stepper.releaseStepSize(stepping, kActor);
        stepper.updateStepSize(stepping, u, kActor);
      }
    }

    // PathLimitReached::checkAbort
    const double distance = pathLimit - std::abs(stepping.pathAccumulated);
    if (std::abs(distance) < std::abs(tolerance)) {
      return Stop::PathLimit;
    }
    stepper.updateStepSize(stepping, distance, kActor);
    return Stop::None;
  };

  Stop stop = check();
  for (; stop == Stop::None && state.steps < state.options.maxSteps;
       ++state.steps) {
    if (!stepper.step(stepping, propDir, nullptr).ok()) {
      return std::nullopt;
    }
    stepper.releaseStepSize(stepping, kActor);
    stop = check();
  }
  if (stop == Stop::None) {
    return std::nullopt;
  }

  if (stop == Stop::Left) {
    // A particle that starts inside the field has a path limit of half a turn.
    // It ends the propagation before the overflow, and without a result.
    auto startField =
        stepper.getField(stepping, start.position(state.options.geoContext));
    if (!startField.ok() || *startField != Vector3::Zero()) {
      return std::nullopt;
    }
    const Vector3 dir = stepper.direction(stepping);
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    BoundVector pars = BoundVector::Zero();
    pars[eBoundLoc0] = kNaN;
    pars[eBoundLoc1] = kNaN;
    pars[eBoundPhi] = VectorHelpers::phi(dir);
    pars[eBoundTheta] = VectorHelpers::theta(dir);
    pars[eBoundQOverP] = start.qOverP();
    return toPerigeeResult(BoundTrackParameters(surface.getSharedPtr(), pars,
                                                std::nullopt,
                                                start.particleHypothesis()));
  }

  auto bound = stepper.boundState(stepping, surface);
  if (!bound.ok()) {
    return std::nullopt;
  }
  return toPerigeeResult(std::get<0>(*bound));
}

}  // namespace ActsExamples::detail

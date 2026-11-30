// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file glm.hpp
 * @brief The GLM headers behind the inline bodies of the @c core::math types.
 *
 * Only the headers under @c core/math/ include this, after their type's
 * definition, for the inline functions that do the arithmetic through GLM
 * and the conversions next to them (@c core::math::detail::to_glm and
 * @c from_glm). Code outside @c core/math names no @c glm:: type or
 * function: it reaches vectors, matrices and quaternions through
 * @c core::math alone, and GLM is an implementation detail it compiles but
 * never spells.
 */

#pragma once

// glm/gtx/ (glm::rotate and glm::scale without a matrix, glm::eulerAngles'
// companions) refuses to compile without it.
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/quaternion.hpp>
#include <glm/gtx/transform.hpp>

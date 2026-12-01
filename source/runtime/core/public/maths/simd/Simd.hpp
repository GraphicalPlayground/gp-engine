// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

// Foundation
#include "maths/simd/SimdArg.hpp"         // IWYU pragma: export
#include "maths/simd/SimdConcepts.hpp"    // IWYU pragma: export
#include "maths/simd/SimdConfig.hpp"      // IWYU pragma: export
#include "maths/simd/SimdConstants.hpp"   // IWYU pragma: export
#include "maths/simd/SimdForward.hpp"     // IWYU pragma: export
#include "maths/simd/SimdMemory.hpp"      // IWYU pragma: export
#include "maths/simd/SimdTraits.hpp"      // IWYU pragma: export
#include "maths/simd/SimdTypes.hpp"       // IWYU pragma: export

// Byte Groups
#include "maths/simd/byte/ByteGroup.hpp"   // IWYU pragma: export

// Masks
#include "maths/simd/mask/Mask4D.hpp"       // IWYU pragma: export
#include "maths/simd/mask/Mask4F.hpp"       // IWYU pragma: export
#include "maths/simd/mask/Mask4I.hpp"       // IWYU pragma: export
#include "maths/simd/mask/Mask4Q.hpp"       // IWYU pragma: export
#include "maths/simd/mask/MaskCommon.hpp"   // IWYU pragma: export

// Scalars
#include "maths/simd/scalar/ScalarCommon.hpp"   // IWYU pragma: export
#include "maths/simd/scalar/ScalarD.hpp"        // IWYU pragma: export
#include "maths/simd/scalar/ScalarF.hpp"        // IWYU pragma: export

// Vectors
#include "maths/simd/vector/Vector4D.hpp"       // IWYU pragma: export
#include "maths/simd/vector/Vector4F.hpp"       // IWYU pragma: export
#include "maths/simd/vector/VectorCommon.hpp"   // IWYU pragma: export

// Quaternions
#include "maths/simd/quat/QuatCommon.hpp"   // IWYU pragma: export
#include "maths/simd/quat/QuatD.hpp"        // IWYU pragma: export
#include "maths/simd/quat/QuatF.hpp"        // IWYU pragma: export

// Matrices
#include "maths/simd/matrix/Matrix2x2D.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix2x2F.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix3x3D.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix3x3F.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix3x4D.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix3x4F.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix4x4D.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/Matrix4x4F.hpp"     // IWYU pragma: export
#include "maths/simd/matrix/MatrixCommon.hpp"   // IWYU pragma: export

// Transforms
#include "maths/simd/transform/TransformCommon.hpp"   // IWYU pragma: export
#include "maths/simd/transform/VQD.hpp"               // IWYU pragma: export
#include "maths/simd/transform/VQF.hpp"               // IWYU pragma: export
#include "maths/simd/transform/VQMD.hpp"              // IWYU pragma: export
#include "maths/simd/transform/VQMF.hpp"              // IWYU pragma: export
#include "maths/simd/transform/VQSD.hpp"              // IWYU pragma: export
#include "maths/simd/transform/VQSF.hpp"              // IWYU pragma: export
#include "maths/simd/transform/VQVD.hpp"              // IWYU pragma: export
#include "maths/simd/transform/VQVF.hpp"              // IWYU pragma: export

// Camera & Packing
#include "maths/simd/camera/CameraUtilsD.hpp"    // IWYU pragma: export
#include "maths/simd/camera/CameraUtilsF.hpp"    // IWYU pragma: export
#include "maths/simd/packing/PackQuatD.hpp"      // IWYU pragma: export
#include "maths/simd/packing/PackQuatF.hpp"      // IWYU pragma: export
#include "maths/simd/packing/PackVector4F.hpp"   // IWYU pragma: export

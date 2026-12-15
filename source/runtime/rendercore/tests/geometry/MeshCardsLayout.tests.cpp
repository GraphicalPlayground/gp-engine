// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/MeshCardsLayout.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(MeshCardsLayoutTest, AxisBasesAreOrthonormal)
{
    for (UInt32 a = 0u; a < kMeshCardsMaxPerMesh; ++a)
    {
        Float32 r[3]{};
        Float32 u[3]{};
        Float32 n[3]{};
        getMeshCardAxisBasis(static_cast<MeshCardAxis>(a), r, u, n);

        const Float32 lenR = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
        const Float32 lenU = u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
        const Float32 lenN = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        EXPECT_FLOAT_EQ(lenR, 1.0f);
        EXPECT_FLOAT_EQ(lenU, 1.0f);
        EXPECT_FLOAT_EQ(lenN, 1.0f);

        EXPECT_FLOAT_EQ(r[0] * u[0] + r[1] * u[1] + r[2] * u[2], 0.0f);
        EXPECT_FLOAT_EQ(r[0] * n[0] + r[1] * n[1] + r[2] * n[2], 0.0f);
        EXPECT_FLOAT_EQ(u[0] * n[0] + u[1] * n[1] + u[2] * n[2], 0.0f);
    }
}

TEST(MeshCardsLayoutTest, ChunkValidatorAcceptsValidAndRejectsCorrupt)
{
    MeshCardsHeader header{};
    header.localBoundsMin[0] = -1.0f;
    header.localBoundsMin[1] = -1.0f;
    header.localBoundsMin[2] = -1.0f;
    header.localBoundsMax[0] = 1.0f;
    header.localBoundsMax[1] = 1.0f;
    header.localBoundsMax[2] = 1.0f;
    header.cardCount = 1u;
    header.cardAxisMask = 1u << static_cast<UInt32>(MeshCardAxis::PosY);

    MeshCardDesc card{};
    card.axisDirection = static_cast<UInt32>(MeshCardAxis::PosY);
    card.localExtent[0] = 1.0f;
    card.localExtent[1] = 1.0f;
    card.localExtent[2] = 0.1f;
    card.surfaceAreaWeight = 4.0f;

    gp::Vector<UInt8> bytes{};
    bytes.resize(sizeof(header) + sizeof(card), 0u);
    gp::memory::copyMemory(bytes.data(), &header, sizeof(header));
    gp::memory::copyMemory(bytes.data() + sizeof(header), &card, sizeof(card));

    EXPECT_TRUE(isValidMeshCardsChunk(gp::ConstVectorView<UInt8>(bytes.data(), bytes.size())));
    EXPECT_FALSE(isValidMeshCardsChunk(gp::ConstVectorView<UInt8>(bytes.data(), bytes.size() - 1u)));

    // Invalid axis direction must be rejected.
    card.axisDirection = 9u;
    gp::memory::copyMemory(bytes.data() + sizeof(header), &card, sizeof(card));
    EXPECT_FALSE(isValidMeshCardsChunk(gp::ConstVectorView<UInt8>(bytes.data(), bytes.size())));
}

}   // namespace gp::rendercore::tests

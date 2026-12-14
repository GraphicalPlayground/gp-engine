// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/MaterialBlob.hpp"
#include "memory/Memory.hpp"

namespace gp::asset
{

bool readMaterialChunk(const gp::ConstVectorView<UInt8> bytes, MaterialBlobData& outMaterial) noexcept
{
    if (bytes.size() != sizeof(MaterialBlobData))
    {
        return false;
    }

    MaterialBlobData material{};
    gp::memory::copyMemory(&material, bytes.data(), sizeof(material));
    if (material.alphaMode > MaterialAlphaMode::Blend)
    {
        return false;
    }

    outMaterial = material;
    return true;
}

}   // namespace gp::asset

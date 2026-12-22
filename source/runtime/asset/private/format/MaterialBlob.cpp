// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/MaterialBlob.hpp"
#include "hashing/XxHash.hpp"
#include "memory/Memory.hpp"

namespace gp::asset
{

bool readMaterialChunk(const gp::ConstVectorView<UInt8> bytes, MaterialBlobData& outMaterial) noexcept
{
    if (bytes.size() != sizeof(MaterialBlobData) && bytes.size() != kMaterialBlobDataBaseSize)
    {
        return false;
    }

    // A base-size chunk (cooked before the closure block) keeps the closure defaults: every closure off.
    MaterialBlobData material{};
    gp::memory::copyMemory(&material, bytes.data(), static_cast<USize>(bytes.size()));
    if (material.alphaMode > MaterialAlphaMode::Blend)
    {
        return false;
    }

    outMaterial = material;
    return true;
}

bool readMaterialShaderChunk(const gp::ConstVectorView<UInt8> bytes, MaterialShaderChunkView& outView) noexcept
{
    constexpr UInt64 kHeaderBytes = sizeof(MaterialShaderBlobHeader);
    if (bytes.size() < kHeaderBytes)
    {
        return false;
    }

    MaterialShaderBlobHeader header{};
    gp::memory::copyMemory(&header, bytes.data(), sizeof(header));
    const UInt64 recordBytes = static_cast<UInt64>(header.parameterCount) * sizeof(MaterialParameterBlobRecord);
    const UInt64 expectedBytes = kHeaderBytes + recordBytes + header.nameByteCount + header.hlslByteCount;
    if (expectedBytes != bytes.size() || header.hlslByteCount == 0u)
    {
        return false;
    }

    const char* const names = reinterpret_cast<const char*>(bytes.data() + kHeaderBytes + recordBytes);
    const MaterialParameterBlobRecord* const records =
        reinterpret_cast<const MaterialParameterBlobRecord*>(bytes.data() + kHeaderBytes);
    const gp::StringView hlsl(names + header.nameByteCount, header.hlslByteCount);
    gp::hashing::XxHash64 hasher{};
    hasher.update(static_cast<const void*>(hlsl.data()), hlsl.size());
    if (hasher.finalize() != header.shaderHash)
    {
        return false;
    }

    for (UInt32 i = 0u; i < header.parameterCount; ++i)
    {
        const MaterialParameterBlobRecord& record = records[i];
        const bool isTexture = record.kind == MaterialParameterKind::Texture;
        const UInt32 slotCount = isTexture ? header.textureParameterCount : header.parameterVectorCount;
        const bool isNameInBounds = record.nameLength > 0u &&
                                    static_cast<UInt64>(record.nameOffset) + record.nameLength <= header.nameByteCount;
        if (record.kind > MaterialParameterKind::Texture || record.slot >= slotCount || !isNameInBounds ||
            record.textureFallback > MaterialTextureFallback::FlatNormal)
        {
            return false;
        }
    }

    outView.header = header;
    outView.parameters = gp::ConstVectorView<MaterialParameterBlobRecord>(records, header.parameterCount);
    outView.names = gp::StringView(names, header.nameByteCount);
    outView.hlsl = hlsl;
    return true;
}

void writeMaterialShaderChunk(
    const MaterialShaderBlobHeader& header,
    const gp::ConstVectorView<MaterialParameterBlobEntry> parameters,
    const gp::StringView hlsl,
    gp::Vector<UInt8>& outBytes
) noexcept
{
    MaterialShaderBlobHeader finalHeader = header;
    finalHeader.parameterCount = static_cast<UInt32>(parameters.size());
    finalHeader.nameByteCount = 0u;
    finalHeader.hlslByteCount = static_cast<UInt32>(hlsl.size());
    for (const MaterialParameterBlobEntry& entry: parameters)
    {
        finalHeader.nameByteCount += static_cast<UInt32>(entry.name.size());
    }

    const UInt64 recordBytes = parameters.size() * sizeof(MaterialParameterBlobRecord);
    outBytes.resize(sizeof(finalHeader) + recordBytes + finalHeader.nameByteCount + finalHeader.hlslByteCount);
    UInt8* const base = outBytes.data();
    gp::memory::copyMemory(base, &finalHeader, sizeof(finalHeader));

    UInt8* const nameBase = base + sizeof(finalHeader) + recordBytes;
    UInt32 nameOffset = 0u;
    for (UInt64 i = 0u; i < parameters.size(); ++i)
    {
        MaterialParameterBlobRecord record = parameters[i].record;
        record.nameOffset = nameOffset;
        record.nameLength = static_cast<UInt8>(parameters[i].name.size());
        gp::memory::copyMemory(base + sizeof(finalHeader) + i * sizeof(record), &record, sizeof(record));
        gp::memory::copyMemory(nameBase + nameOffset, parameters[i].name.data(), parameters[i].name.size());
        nameOffset += record.nameLength;
    }

    gp::memory::copyMemory(nameBase + finalHeader.nameByteCount, hlsl.data(), hlsl.size());
}

}   // namespace gp::asset

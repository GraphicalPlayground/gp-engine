// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGGraphSnapshot.hpp"
#include "maths/base/Arithmetic.hpp"

namespace gp::rdg
{

void applySnapshotPassTimings(RDGGraphSnapshot& snapshot, const gp::ConstVectorView<RDGPassTiming> timings) noexcept
{
    for (gp::UInt32 i = 0u; i < snapshot.livePassCount; ++i)
    {
        RDGSnapshotPass& pass = snapshot.passes[i];
        gp::UInt32 earlierSameName = 0u;
        for (gp::UInt32 j = 0u; j < i; ++j)
        {
            earlierSameName += (snapshot.passes[j].name == pass.name) ? 1u : 0u;
        }
        for (const RDGPassTiming& timing: timings)
        {
            if (timing.name != pass.name)
            {
                continue;
            }
            if (earlierSameName == 0u)
            {
                pass.gpuMilliseconds = timing.milliseconds;
                pass.gpuBeginMilliseconds = timing.beginMilliseconds;
                pass.gpuEndMilliseconds = timing.endMilliseconds;
                break;
            }
            --earlierSameName;
        }
    }
}

void resolveSnapshotScopeTimings(RDGGraphSnapshot& snapshot) noexcept
{
    for (RDGSnapshotScope& scope: snapshot.scopes)
    {
        scope.gpuMilliseconds = -1.0f;
        scope.gpuBeginMilliseconds = -1.0f;
        scope.gpuEndMilliseconds = -1.0f;
    }

    const gp::UInt32 scopeCount = static_cast<gp::UInt32>(snapshot.scopes.size());
    for (const RDGSnapshotPass& pass: snapshot.passes)
    {
        if (pass.gpuBeginMilliseconds < 0.0f || pass.gpuEndMilliseconds < 0.0f)
        {
            continue;
        }
        // Parents are always opened before their children, so the walk to the root terminates.
        for (gp::UInt32 index = pass.eventScope; index < scopeCount; index = snapshot.scopes[index].scope.parent)
        {
            RDGSnapshotScope& scope = snapshot.scopes[index];
            const bool isFirstTiming = scope.gpuBeginMilliseconds < 0.0f;
            scope.gpuBeginMilliseconds = isFirstTiming
                                             ? pass.gpuBeginMilliseconds
                                             : gp::math::min(scope.gpuBeginMilliseconds, pass.gpuBeginMilliseconds);
            scope.gpuEndMilliseconds = isFirstTiming ? pass.gpuEndMilliseconds
                                                     : gp::math::max(scope.gpuEndMilliseconds, pass.gpuEndMilliseconds);
            scope.gpuMilliseconds = scope.gpuEndMilliseconds - scope.gpuBeginMilliseconds;
        }
    }
}

gp::UInt32 findSnapshotTextureVersion(
    const RDGGraphSnapshot& snapshot, const gp::UInt32 passIndex, const gp::UInt32 textureIndex
) noexcept
{
    const auto writesTexture = [&snapshot, textureIndex](const RDGSnapshotPass& pass) -> bool
    {
        for (gp::UInt32 i = 0u; i < pass.accessCount; ++i)
        {
            const RDGSnapshotAccess& access = snapshot.accesses[pass.accessOffset + i];
            if (access.isWrite && access.resourceKind == RDGResourceKind::Texture &&
                access.resourceIndex == textureIndex)
            {
                return true;
            }
        }
        return false;
    };

    if (passIndex >= snapshot.passes.size() || !writesTexture(snapshot.passes[passIndex]))
    {
        return 0u;
    }
    const gp::UInt32 declarationIndex = snapshot.passes[passIndex].declarationIndex;
    gp::UInt32 version = 0u;
    for (const RDGSnapshotPass& pass: snapshot.passes)
    {
        if (pass.declarationIndex <= declarationIndex && writesTexture(pass))
        {
            ++version;
        }
    }
    return version;
}

}   // namespace gp::rdg

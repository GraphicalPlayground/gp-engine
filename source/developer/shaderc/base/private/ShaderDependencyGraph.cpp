// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderDependencyGraph.hpp"
#include "threading/sync/SharedLock.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Sentinel index returned when a node is not found in a linear vector table.
inline constexpr gp::USize kInvalidNodeIndex = static_cast<gp::USize>(-1);

/// @brief Checks whether `list` already contains a string equal to `value`.
/// @param[in] list Vector to search.
/// @param[in] value String view to locate.
/// @return True if present.
[[nodiscard]] bool containsString(const gp::Vector<gp::String>& list, const gp::StringView value) noexcept
{
    for (const gp::String& item: list)
    {
        if (item.view() == value)
        {
            return true;
        }
    }
    return false;
}

/// @brief Appends `value` to `list` only if not already present.
/// @param[in,out] list Target vector.
/// @param[in] value String view to insert.
void appendUniqueString(gp::Vector<gp::String>& list, const gp::StringView value) noexcept
{
    if (!value.isEmpty() && !containsString(list, value))
    {
        list.emplaceBack(value);
    }
}

/// @brief Removes the first occurrence of `value` from `list` using O(1) swap-erase.
/// @param[in,out] list Target vector.
/// @param[in] value String view to remove.
void removeString(gp::Vector<gp::String>& list, const gp::StringView value) noexcept
{
    for (gp::USize i = 0u; i < list.size(); ++i)
    {
        if (list[i].view() == value)
        {
            list.removeAtSwap(i);
            return;
        }
    }
}

}   // namespace

void ShaderDependencyGraph::registerShaderDependencies(
    const gp::StringView shaderKey, const gp::ConstVectorView<gp::String> dependentVirtualPaths
) noexcept
{
    if (shaderKey.isEmpty())
    {
        return;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);

    // Clear stale reverse edges if this shader was previously registered.
    gp::USize shaderIdx = findShaderNodeLocked(shaderKey);
    if (shaderIdx != kInvalidNodeIndex)
    {
        for (const gp::String& oldFile: m_shaders[shaderIdx].directFiles)
        {
            const gp::USize fileIdx = findFileNodeLocked(oldFile.view());
            if (fileIdx != kInvalidNodeIndex)
            {
                removeString(m_files[fileIdx].dependentShaders, shaderKey);
            }
        }
        m_shaders[shaderIdx].directFiles.clear();
    }
    else
    {
        ShaderNode node{};
        node.shaderKey = gp::String(shaderKey);
        m_shaders.pushBack(std::move(node));
        shaderIdx = m_shaders.size() - 1u;
    }

    // Insert deduplicated forward and reverse edges.
    for (const gp::String& filePath: dependentVirtualPaths)
    {
        if (filePath.isEmpty())
        {
            continue;
        }
        if (!containsString(m_shaders[shaderIdx].directFiles, filePath.view()))
        {
            m_shaders[shaderIdx].directFiles.pushBack(filePath);
            const gp::USize fileIdx = findOrAddFileNodeLocked(filePath.view());
            appendUniqueString(m_files[fileIdx].dependentShaders, shaderKey);
        }
    }
}

void ShaderDependencyGraph::registerIncludeEdge(
    const gp::StringView parentVirtualPath, const gp::StringView childVirtualPath
) noexcept
{
    if (parentVirtualPath.isEmpty() || childVirtualPath.isEmpty())
    {
        return;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize parentIdx = findOrAddFileNodeLocked(parentVirtualPath);
    const gp::USize childIdx = findOrAddFileNodeLocked(childVirtualPath);

    appendUniqueString(m_files[parentIdx].includes, childVirtualPath);
    appendUniqueString(m_files[childIdx].includedBy, parentVirtualPath);
}

bool ShaderDependencyGraph::unregisterShader(const gp::StringView shaderKey) noexcept
{
    if (shaderKey.isEmpty())
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize shaderIdx = findShaderNodeLocked(shaderKey);
    if (shaderIdx == kInvalidNodeIndex)
    {
        return false;
    }

    for (const gp::String& filePath: m_shaders[shaderIdx].directFiles)
    {
        const gp::USize fileIdx = findFileNodeLocked(filePath.view());
        if (fileIdx != kInvalidNodeIndex)
        {
            removeString(m_files[fileIdx].dependentShaders, shaderKey);
        }
    }

    m_shaders.removeAtSwap(shaderIdx);
    return true;
}

bool ShaderDependencyGraph::getDirectDependencies(
    const gp::StringView shaderKey, gp::Vector<gp::String>& outPaths
) const noexcept
{
    outPaths.clear();
    if (shaderKey.isEmpty())
    {
        return false;
    }

    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize shaderIdx = findShaderNodeLocked(shaderKey);
    if (shaderIdx == kInvalidNodeIndex)
    {
        return false;
    }

    outPaths.reserve(m_shaders[shaderIdx].directFiles.size());
    for (const gp::String& filePath: m_shaders[shaderIdx].directFiles)
    {
        outPaths.pushBack(filePath);
    }
    return true;
}

void ShaderDependencyGraph::collectAffectedShaders(
    const gp::ConstVectorView<gp::String> changedVirtualPaths, gp::Vector<gp::String>& outAffectedShaders
) const noexcept
{
    outAffectedShaders.clear();
    if (changedVirtualPaths.isEmpty())
    {
        return;
    }

    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);

    gp::Vector<gp::UInt8> visitedFiles{};
    visitedFiles.resize(m_files.size(), 0u);

    gp::Vector<gp::USize> workQueue{};
    workQueue.reserve(changedVirtualPaths.size());

    for (const gp::String& changedPath: changedVirtualPaths)
    {
        const gp::USize fileIdx = findFileNodeLocked(changedPath.view());
        if ((fileIdx != kInvalidNodeIndex) && (visitedFiles[fileIdx] == 0u))
        {
            visitedFiles[fileIdx] = 1u;
            workQueue.pushBack(fileIdx);
        }
    }

    gp::USize head = 0u;
    while (head < workQueue.size())
    {
        const gp::USize currentIdx = workQueue[head++];
        const FileNode& node = m_files[currentIdx];

        for (const gp::String& shaderKey: node.dependentShaders)
        {
            appendUniqueString(outAffectedShaders, shaderKey.view());
        }

        for (const gp::String& parentPath: node.includedBy)
        {
            const gp::USize parentIdx = findFileNodeLocked(parentPath.view());
            if ((parentIdx != kInvalidNodeIndex) && (visitedFiles[parentIdx] == 0u))
            {
                visitedFiles[parentIdx] = 1u;
                workQueue.pushBack(parentIdx);
            }
        }
    }
}

bool ShaderDependencyGraph::hasIncludeCycle(const gp::StringView startVirtualPath) const noexcept
{
    if (startVirtualPath.isEmpty())
    {
        return false;
    }

    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize startIdx = findFileNodeLocked(startVirtualPath);
    if (startIdx == kInvalidNodeIndex)
    {
        return false;
    }

    // 3-color iterative DFS: 0 = unvisited, 1 = on active recursion stack, 2 = completely explored.
    gp::Vector<gp::UInt8> state{};
    state.resize(m_files.size(), 0u);

    struct StackFrame
    {
        gp::USize fileIdx{ 0u };
        gp::USize nextChild{ 0u };
    };

    gp::Vector<StackFrame> stack{};
    state[startIdx] = 1u;
    stack.pushBack(StackFrame{ startIdx, 0u });

    while (!stack.isEmpty())
    {
        StackFrame& frame = stack.back();
        const FileNode& node = m_files[frame.fileIdx];

        if (frame.nextChild < node.includes.size())
        {
            const gp::String& childPath = node.includes[frame.nextChild++];
            const gp::USize childIdx = findFileNodeLocked(childPath.view());
            if (childIdx == kInvalidNodeIndex)
            {
                continue;
            }
            if (state[childIdx] == 1u)
            {
                return true;
            }
            if (state[childIdx] == 0u)
            {
                state[childIdx] = 1u;
                stack.pushBack(StackFrame{ childIdx, 0u });
            }
        }
        else
        {
            state[frame.fileIdx] = 2u;
            stack.popBack();
        }
    }

    return false;
}

gp::USize ShaderDependencyGraph::getTrackedShaderCount() const noexcept
{
    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    return m_shaders.size();
}

gp::USize ShaderDependencyGraph::getTrackedFileCount() const noexcept
{
    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    return m_files.size();
}

void ShaderDependencyGraph::clear() noexcept
{
    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    m_shaders.clear();
    m_files.clear();
}

gp::USize ShaderDependencyGraph::findFileNodeLocked(const gp::StringView virtualPath) const noexcept
{
    for (gp::USize i = 0u; i < m_files.size(); ++i)
    {
        if (m_files[i].virtualPath.view() == virtualPath)
        {
            return i;
        }
    }
    return kInvalidNodeIndex;
}

gp::USize ShaderDependencyGraph::findOrAddFileNodeLocked(const gp::StringView virtualPath) noexcept
{
    const gp::USize existing = findFileNodeLocked(virtualPath);
    if (existing != kInvalidNodeIndex)
    {
        return existing;
    }

    FileNode node{};
    node.virtualPath = gp::String(virtualPath);
    m_files.pushBack(std::move(node));
    return m_files.size() - 1u;
}

gp::USize ShaderDependencyGraph::findShaderNodeLocked(const gp::StringView shaderKey) const noexcept
{
    for (gp::USize i = 0u; i < m_shaders.size(); ++i)
    {
        if (m_shaders[i].shaderKey.view() == shaderKey)
        {
            return i;
        }
    }
    return kInvalidNodeIndex;
}

}   // namespace gp::shaderc

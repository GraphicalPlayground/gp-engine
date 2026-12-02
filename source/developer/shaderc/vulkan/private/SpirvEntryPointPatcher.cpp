// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "SpirvEntryPointPatcher.hpp"
#include "hashing/Crc32.hpp"
#include "memory/Memory.hpp"
#include "VulkanBlobTypes.hpp"

namespace gp::shaderc::vulkan
{

namespace
{

/// @brief SPIR-V header length in 32-bit words (magic, version, generator, bound, schema).
inline constexpr gp::USize kSpirvHeaderWords = 5u;

/// @brief SPIR-V opcode for `OpEntryPoint`.
inline constexpr gp::UInt16 kOpEntryPoint = 15u;

/// @brief SPIR-V opcode for `OpDecorate`.
inline constexpr gp::UInt16 kOpDecorate = 71u;

/// @brief SPIR-V decoration enum value for `DescriptorSet`.
inline constexpr gp::UInt32 kDecorationDescriptorSet = 34u;

/// @brief SPIR-V decoration enum value for `Binding`.
inline constexpr gp::UInt32 kDecorationBinding = 33u;

/// @brief Fixed character length of `"main_<8hex>_<8hex>"` excluding null terminator (`22` chars).
inline constexpr gp::USize kMangledNameLength = 22u;

/// @brief Fixed 32-bit word count occupied by a 22-char null-terminated SPIR-V string literal (`ceil(23 / 4) == 6`).
inline constexpr gp::USize kMangledNameWords = 6u;

/// @brief Writes `value` as 8 lowercase hex digits into `outDigits`.
/// @param[in] value 32-bit value to format.
/// @param[out] outDigits Destination buffer of at least 8 bytes.
void writeHex8Lower(const gp::UInt32 value, char* const outDigits) noexcept
{
    constexpr char kDigits[] = "0123456789abcdef";
    for (gp::UInt32 i = 0u; i < 8u; ++i)
    {
        const gp::UInt32 nibble = (value >> ((7u - i) * 4u)) & 0xFu;
        outDigits[i] = kDigits[nibble];
    }
}

/// @brief Measures the null-terminated SPIR-V literal string starting at `words[startWord]` bounded by `maxWords`.
/// @param[in] words SPIR-V word stream.
/// @param[in] startWord First word of the literal string.
/// @param[in] maxWords Maximum number of words available in the instruction.
/// @param[out] outString Receives the decoded string.
/// @param[out] outWordCount Receives the number of 32-bit words consumed by the literal (including null padding).
/// @return True if a null terminator was found within `maxWords`.
[[nodiscard]] bool readSpirvLiteralString(
    const gp::ConstVectorView<gp::UInt32> words,
    const gp::USize startWord,
    const gp::USize maxWords,
    gp::String& outString,
    gp::USize& outWordCount
) noexcept
{
    outString.clear();
    outWordCount = 0u;

    for (gp::USize w = 0u; w < maxWords; ++w)
    {
        const gp::UInt32 word = words[startWord + w];
        for (gp::UInt32 byteIdx = 0u; byteIdx < 4u; ++byteIdx)
        {
            const char ch = static_cast<char>((word >> (byteIdx * 8u)) & 0xFFu);
            if (ch == '\0')
            {
                outWordCount = w + 1u;
                return true;
            }
            outString.pushBack(ch);
        }
    }

    return false;
}

}   // namespace

bool SpirvEntryPointPatcher::patchEntryPoint(
    const gp::ConstVectorView<gp::UInt32> inputWords,
    const gp::StringView originalEntryPoint,
    gp::Vector<gp::UInt32>& outPatchedWords,
    gp::UInt32& outSpirvCrc,
    gp::String& outMangledName
) noexcept
{
    outPatchedWords.clear();
    outSpirvCrc = 0u;
    outMangledName.clear();

    if ((inputWords.size() <= kSpirvHeaderWords) || (inputWords[0u] != kSpirvMagicWord) || originalEntryPoint.isEmpty())
    {
        return false;
    }

    // Locate the matching `OpEntryPoint` instruction.
    gp::USize cursor = kSpirvHeaderWords;
    gp::USize targetInstOffset = 0u;
    gp::USize targetInstWordCount = 0u;
    gp::USize oldNameWordCount = 0u;
    bool found = false;

    while (cursor < inputWords.size())
    {
        const gp::UInt32 headerWord = inputWords[cursor];
        const gp::UInt16 opcode = static_cast<gp::UInt16>(headerWord & 0xFFFFu);
        const gp::USize wordCount = static_cast<gp::USize>(headerWord >> 16u);
        if ((wordCount == 0u) || ((cursor + wordCount) > inputWords.size()))
        {
            return false;
        }

        if ((opcode == kOpEntryPoint) && (wordCount >= 4u))
        {
            gp::String name{};
            gp::USize nameWords = 0u;
            if (readSpirvLiteralString(inputWords, cursor + 3u, wordCount - 3u, name, nameWords) &&
                (name.view() == originalEntryPoint))
            {
                targetInstOffset = cursor;
                targetInstWordCount = wordCount;
                oldNameWordCount = nameWords;
                found = true;
                break;
            }
        }

        cursor += wordCount;
    }

    if (!found)
    {
        return false;
    }

    // Compute deterministic CRC-32 of the pre-patch SPIR-V module.
    gp::hashing::Crc32 crcHasher{};
    crcHasher.update(inputWords.data(), inputWords.size() * sizeof(gp::UInt32));
    const gp::UInt32 spirvCrc = crcHasher.finalize();

    // Final SPIR-V word count is known deterministically because the mangled name is always 6 words.
    const gp::USize finalWordCount = (inputWords.size() - oldNameWordCount) + kMangledNameWords;
    const gp::UInt32 finalSizeInBytes = static_cast<gp::UInt32>(finalWordCount * sizeof(gp::UInt32));
    const gp::USize newInstWordCount = (targetInstWordCount - oldNameWordCount) + kMangledNameWords;
    if (newInstWordCount > 0xFFFFu)
    {
        return false;
    }

    // Format "main_<sizeHex8>_<crcHex8>" matching `rhi/vulkan::VulkanShader::VulkanShader()`.
    char nameBuffer[kMangledNameWords * 4u]{};
    nameBuffer[0] = 'm';
    nameBuffer[1] = 'a';
    nameBuffer[2] = 'i';
    nameBuffer[3] = 'n';
    nameBuffer[4] = '_';
    writeHex8Lower(finalSizeInBytes, nameBuffer + 5);
    nameBuffer[13] = '_';
    writeHex8Lower(spirvCrc, nameBuffer + 14);
    nameBuffer[22] = '\0';
    nameBuffer[23] = '\0';

    gp::UInt32 nameWords[kMangledNameWords]{};
    gp::memory::copyMemory(nameWords, nameBuffer, sizeof(nameWords));

    // Reassemble patched SPIR-V stream preserving all instructions and OpEntryPoint interface IDs.
    outPatchedWords.reserve(finalWordCount);

    // 1. Copy everything before the target OpEntryPoint.
    for (gp::USize i = 0u; i < targetInstOffset; ++i)
    {
        outPatchedWords.pushBack(inputWords[i]);
    }

    // 2. Emit patched OpEntryPoint header, ExecutionModel, EntryPoint <id>, and 6-word mangled name.
    const gp::UInt32 newHeaderWord =
        (static_cast<gp::UInt32>(newInstWordCount) << 16u) | static_cast<gp::UInt32>(kOpEntryPoint);
    outPatchedWords.pushBack(newHeaderWord);
    outPatchedWords.pushBack(inputWords[targetInstOffset + 1u]);
    outPatchedWords.pushBack(inputWords[targetInstOffset + 2u]);
    for (gp::USize w = 0u; w < kMangledNameWords; ++w)
    {
        outPatchedWords.pushBack(nameWords[w]);
    }

    // 3. Copy trailing OpEntryPoint interface variable <id>s and all remaining instructions.
    const gp::USize afterOldName = targetInstOffset + 3u + oldNameWordCount;
    for (gp::USize i = afterOldName; i < inputWords.size(); ++i)
    {
        outPatchedWords.pushBack(inputWords[i]);
    }

    outSpirvCrc = spirvCrc;
    outMangledName = gp::String(gp::StringView(nameBuffer, kMangledNameLength));
    return true;
}

void SpirvEntryPointPatcher::patchDescriptorSet(gp::Vector<gp::UInt32>& ioWords, const gp::UInt32 targetSet) noexcept
{
    if ((targetSet == 0u) || (ioWords.size() <= kSpirvHeaderWords) || (ioWords[0u] != kSpirvMagicWord))
    {
        return;
    }

    gp::USize cursor = kSpirvHeaderWords;
    while (cursor < ioWords.size())
    {
        const gp::UInt32 headerWord = ioWords[cursor];
        const gp::UInt16 opcode = static_cast<gp::UInt16>(headerWord & 0xFFFFu);
        const gp::USize wordCount = static_cast<gp::USize>(headerWord >> 16u);
        if ((wordCount == 0u) || ((cursor + wordCount) > ioWords.size()))
        {
            return;
        }

        // OpDecorate <TargetId> DescriptorSet <SetIndex> (4 words total)
        if ((opcode == kOpDecorate) && (wordCount == 4u) && (ioWords[cursor + 2u] == kDecorationDescriptorSet) &&
            (ioWords[cursor + 3u] == 0u))
        {
            ioWords[cursor + 3u] = targetSet;
        }

        cursor += wordCount;
    }
}

void SpirvEntryPointPatcher::patchBindings(
    gp::Vector<gp::UInt32>& ioWords,
    const gp::ConstVectorView<gp::UInt32> spirvIds,
    const gp::ConstVectorView<gp::UInt32> newBindings
) noexcept
{
    if ((spirvIds.size() != newBindings.size()) || spirvIds.isEmpty() || (ioWords.size() <= kSpirvHeaderWords) ||
        (ioWords[0u] != kSpirvMagicWord))
    {
        return;
    }

    gp::USize cursor = kSpirvHeaderWords;
    while (cursor < ioWords.size())
    {
        const gp::UInt32 headerWord = ioWords[cursor];
        const gp::UInt16 opcode = static_cast<gp::UInt16>(headerWord & 0xFFFFu);
        const gp::USize wordCount = static_cast<gp::USize>(headerWord >> 16u);
        if ((wordCount == 0u) || ((cursor + wordCount) > ioWords.size()))
        {
            return;
        }

        // OpDecorate <TargetId> Binding <NewBinding> (4 words total)
        if ((opcode == kOpDecorate) && (wordCount == 4u) && (ioWords[cursor + 2u] == kDecorationBinding))
        {
            const gp::UInt32 targetId = ioWords[cursor + 1u];
            for (gp::USize i = 0u; i < spirvIds.size(); ++i)
            {
                if (spirvIds[i] == targetId)
                {
                    ioWords[cursor + 3u] = newBindings[i];
                    break;
                }
            }
        }

        cursor += wordCount;
    }
}

}   // namespace gp::shaderc::vulkan

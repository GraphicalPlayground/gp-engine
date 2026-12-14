// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/VisualizeTexture.hpp"
#include "builder/RDGBuilder.hpp"
#include "transfer/RDGCopyPasses.hpp"

namespace gp::renderer
{

void VisualizeTextureCapture::begin(
    gp::rdg::RDGBuilder& builder, const gp::Name name, const gp::UInt32 version
) noexcept
{
    m_name = name;
    m_version = version;
    m_writerCount = 0u;
    m_capture = gp::rdg::RDGTextureHandle{};
    if (version > 0u && !name.isNone())
    {
        builder.setPassObserver(&VisualizeTextureCapture::onPassDeclared, this);
    }
}

void VisualizeTextureCapture::end(gp::rdg::RDGBuilder& builder) noexcept
{
    if (m_version > 0u && !m_name.isNone())
    {
        builder.setPassObserver(nullptr, nullptr);
    }
}

gp::rdg::RDGTextureHandle VisualizeTextureCapture::getCapture() const noexcept
{
    return m_capture;
}

gp::UInt32 VisualizeTextureCapture::getWriterCount() const noexcept
{
    return m_writerCount;
}

void VisualizeTextureCapture::onPassDeclared(
    gp::rdg::RDGBuilder& builder, const gp::rdg::RDGPassHandle pass, void* const userData
) noexcept
{
    VisualizeTextureCapture& capture = *static_cast<VisualizeTextureCapture*>(userData);
    const gp::rdg::RDGTextureHandle written = capture.findWrittenTexture(builder, pass);
    if (!written.isValid() || ++capture.m_writerCount != capture.m_version)
    {
        return;
    }
    const gp::rdg::RDGTextureNode* const source = builder.getTextureNode(written);
    gp::rhi::resource::TextureDesc desc = source->desc;
    desc.flags |= gp::rhi::resource::TextureCreateFlags::ShaderResource;
    capture.m_capture = builder.createTexture("VisualizeTextureCapture", desc);
    static_cast<void>(gp::rdg::addCopyTexturePass(builder, written, capture.m_capture));
}

gp::rdg::RDGTextureHandle VisualizeTextureCapture::findWrittenTexture(
    const gp::rdg::RDGBuilder& builder, const gp::rdg::RDGPassHandle pass
) const noexcept
{
    const gp::rdg::RDGPassNode* const node = builder.getPassNode(pass);
    if (node == nullptr)
    {
        return gp::rdg::RDGTextureHandle{};
    }
    for (const gp::rdg::RDGResourceAccessEdge& edge: node->writes)
    {
        if (edge.resourceKind != gp::rdg::RDGResourceKind::Texture)
        {
            continue;
        }
        const gp::rdg::RDGTextureHandle texture =
            gp::rdg::RDGTextureHandle::make(edge.resourceIndex, builder.getGraphEpoch());
        const gp::rdg::RDGTextureNode* const textureNode = builder.getTextureNode(texture);
        // shortcut: matches by name, so two textures sharing it count as one, fine while names stay unique per frame.
        if (textureNode != nullptr && textureNode->name == m_name)
        {
            return texture;
        }
    }
    return gp::rdg::RDGTextureHandle{};
}

}   // namespace gp::renderer

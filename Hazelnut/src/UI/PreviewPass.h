#pragma once
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"

namespace Hazel
{
// A panel may catch a draft or display error and reuse the same surface
// immediately. Unbinding alone leaves a pending packet on that surface.
template<class Draw>
void RenderPreview(const Ref<Framebuffer>& target, const Ref<Framebuffer>& output, Draw draw)
{
    const auto state=RenderCommand::GetRasterState();
    target->Bind();
    try
    {
        draw();
        target->Unbind();
        target->EncodeOutput(output);
        // Encoding the display packet also binds a viewport.
        RenderCommand::SetRasterState(state);
    }
    catch (...)
    {
        Renderer2D::CancelScene();
        target->Cancel();
        RenderCommand::SetRasterState(state);
        throw;
    }
}
}

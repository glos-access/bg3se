// Mod windows without a picture: the windows and their controls exist and answer, nothing is drawn.
// Our layer reads them from their objects, so a blind player needs no picture of them.
#include <Extender/Client/IMGUI/Backends.h>
#include <Extender/ScriptExtender.h>
#include <imgui.h>
#include <imgui_internal.h>

BEGIN_NS(extui)

class NullBackend : public RenderingBackend
{
public:
    NullBackend(IMGUIManager& ui) : ui_(ui) {}

    void EnableHooks() override {}
    void DisableHooks() override {}
    void InitializeUI() override
    {
        if (initialized_) return;
        auto& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(Width, Height);
        initialized_ = true;
    }
    void DestroyUI() override { initialized_ = false; }
    void NewFrame() override { ImGui::GetIO().DisplaySize = ImVec2(Width, Height); }
    void FinishFrame() override {}
    void ClearFrame() override {}
    std::optional<TextureLoadResult> RegisterTexture(TextureDescriptor*) override { return {}; }
    void UnregisterTexture(TextureOpaqueHandle) override {}
    std::optional<ImTextureID> BindTexture(TextureOpaqueHandle) override { return {}; }
    bool IsInitialized() override { return initialized_; }
    glm::ivec2 GetViewportSize() override { return { Width, Height }; }

private:
    static constexpr int Width = 1920, Height = 1080;
    IMGUIManager& ui_;
    bool initialized_{ false };
};

END_NS()

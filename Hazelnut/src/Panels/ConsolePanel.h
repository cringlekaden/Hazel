#pragma once
#include "Authoring/ConsoleModel.h"
#include <functional>
namespace Hazel
{
class ConsolePanel
{
  public:
    std::function<void()> DocumentProblems; // Main-thread presentation owned by the controller.
    std::function<void(const ConsoleOperation &)> SetupOperationLink;
    explicit ConsolePanel(std::shared_ptr<ConsoleModel> model) : m_Model(std::move(model))
    {
    }
    void Render();
    ConsoleFilter Filter() const {return m_Filter;}
    bool Follow() const {return m_Follow;}
    void Restore(unsigned severities,unsigned sources,const std::string& search,bool follow) {
        m_Filter.Severities=severities;m_Filter.Sources=sources;m_Filter.Search=search;m_Filter.Operation=0;m_Follow=follow;m_Revision=UINT64_MAX;
    }
    void Show()
    {
        Visible = true;
        m_RevealRequested = true;
    } // Explicit user request, never a log/failure callback.
    void ShowMessages()
    {
        m_Operations=false;
        m_Filter.Operation=m_Operation=0;
        m_Revision=UINT64_MAX;
        Show();
    }
    void ShowLatestOperation();
    void ShowOperation(uint64_t id)
    {
        Show();
        m_Operations=true;
        m_Operation=id;
        m_Filter.Operation=id;
        m_Revision=UINT64_MAX;
    }
    bool Visible = false, ExitRequested = false, CancelExit = false, SaveCapture = false;
    bool CapturePreferenceAvailable = true;
    int CaptureLevel = spdlog::level::info;

  private:
    void RefreshRows(bool reset);
    std::shared_ptr<ConsoleModel> m_Model;
    ConsoleFilter m_Filter;
    std::vector<uint64_t> m_Visible, m_Selected;
    uint64_t m_LastSequence = 0, m_Detail = 0, m_Operation = 0;
    uint64_t m_Revision = UINT64_MAX;
    std::vector<ConsoleOperation> m_OperationCache;
    std::optional<ConsoleOperation> m_FailureCache;
    std::string m_CheckedArtifact;
    std::filesystem::path m_ArtifactFolder;
    bool m_FolderExists = false, m_RevealRequested = false;
    bool m_Follow = true, m_Jump = false, m_Operations = false;
};
} // namespace Hazel

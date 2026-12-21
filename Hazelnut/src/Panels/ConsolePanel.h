#pragma once
#include "Authoring/ConsoleModel.h"
#include <functional>
#include <string_view>
namespace Hazel
{
class ConsolePanel
{
    friend class EditorWorkflowSmoke;
  public:
    std::function<void()> OpenHistory;
    std::function<void()> DocumentProblems; // Main-thread presentation owned by the controller.
    std::function<void(const ConsoleOperation &)> SetupOperationLink;
    std::function<void(const ConsoleOperation &, std::string_view)> ScriptLink;
    explicit ConsolePanel(std::shared_ptr<ConsoleModel> model) : m_Model(std::move(model))
    {
    }
    void Render();
    ConsoleFilter Filter() const {return m_Filter;}
    bool Follow() const {return m_Follow;}
    void Restore(unsigned severities,unsigned sources,const std::string& search,bool follow) {
        m_Filter.Severities=severities;m_Filter.Sources=sources;m_Filter.Search=search;m_Filter.Operation=0;m_Follow=follow;m_Revision=UINT64_MAX; m_RowsChanged=true;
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
        m_Revision=UINT64_MAX; m_RowsChanged=true;
        Show();
    }
    void ShowLatestOperation();
    void ShowOperation(uint64_t id)
    {
        Show();
        m_Operations=true;
        m_Operation=id;
        m_Filter.Operation=id;
        m_Revision=UINT64_MAX; m_RowsChanged=true;
    }
    bool Visible = false, ExitRequested = false, CancelExit = false, SaveCapture = false;
    bool CapturePreferenceAvailable = true;
    int CaptureLevel = spdlog::level::info;

  private:
    struct Row
    {
        uint64_t First, Last;
        unsigned Level;
    };
    // Filter changes rebuild these bounded indexes. Steady-state updates only touch
    // the two ends. Keep individual IDs in order for selection and copy.
    std::deque<Row> m_CountRows, m_Rows;
    unsigned m_Counts[6]{};
    bool m_Group = true;
    float m_ListFraction = .56f;
    void RefreshRows(bool reset);
    void Toolbar();
    void Messages();
    void BrowseOccurrence(uint64_t next);
    void Details();
    void OperationDetails(const ConsoleOperation &operation);
    const ConsoleEntry *Find(uint64_t id) const;
    const ConsoleOperation *Result(uint64_t id) const;
    bool m_RowsChanged = false;
    std::shared_ptr<ConsoleModel> m_Model;
    ConsoleFilter m_Filter;
    std::vector<uint64_t> m_Visible, m_Selected;
    uint64_t m_LastDetail = 0, m_LastSequence = 0, m_Detail = 0, m_Operation = 0;
    uint64_t m_Revision = UINT64_MAX;
    std::vector<ConsoleOperation> m_OperationCache;
    std::optional<ConsoleOperation> m_FailureCache;
    std::string m_CheckedArtifact;
    std::filesystem::path m_ArtifactFolder;
    bool m_FolderExists = false, m_RevealRequested = false;
    bool m_Follow = true, m_Jump = false, m_Operations = false;
};
} // namespace Hazel

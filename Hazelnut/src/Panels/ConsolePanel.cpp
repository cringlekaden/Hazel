#include "ConsolePanel.h"
#include "UI/PropertyUI.h"
#include "Hazel/Utils/PlatformUtils.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
namespace Hazel
{
const ConsoleEntry *ConsolePanel::Find(uint64_t id) const
{
    const auto &entries = m_Model->Entries();
    auto it = std::lower_bound(entries.begin(), entries.end(), id,
                               [](const auto &entry, auto key) { return entry.Sequence < key; });
    return it != entries.end() && it->Sequence == id ? &*it : nullptr;
}

const ConsoleOperation *ConsolePanel::Result(uint64_t id) const
{
    for (const auto &op : m_OperationCache)
        if (op.ID == id)
            return &op;
    return m_FailureCache && m_FailureCache->ID == id ? &*m_FailureCache : nullptr;
}

void ConsolePanel::RefreshRows(bool reset)
{
    const auto &entries = m_Model->Entries();
    if (reset || m_RowsChanged)
    {
        m_RowsChanged = false;
        m_Visible.clear();
        m_CountRows.clear();
        m_Rows.clear();
        std::fill_n(m_Counts, 6, 0u);
        m_LastSequence = 0;
    }
    else if (!entries.empty() && entries.back().Sequence == m_LastSequence)
        return;

    const auto first = entries.empty() ? UINT64_MAX : entries.front().Sequence;
    m_Visible.erase(m_Visible.begin(), std::lower_bound(m_Visible.begin(), m_Visible.end(), first));
    for (auto *rows : {&m_CountRows, &m_Rows})
    {
        while (!rows->empty() && rows->front().Last < first)
        {
            if (rows == &m_CountRows)
                --m_Counts[rows->front().Level];
            rows->pop_front();
        }
        if (!rows->empty())
            rows->front().First = std::max(first, rows->front().First);
    }

    // Counters follow search, source and operation. An excluded severity still
    // advertises how many groups would appear if it were turned back on.
    auto filter = m_Filter;
    filter.Severities = 0x3f;
    auto begin = std::upper_bound(entries.begin(), entries.end(), m_LastSequence,
                                  [](auto id, const auto &entry) { return id < entry.Sequence; });
    for (auto it = begin; it != entries.end(); ++it)
    {
        if (!filter.Matches(*it))
            continue;
        const auto level = static_cast<unsigned>(it->Level);
        const auto id = it->Sequence;
        const bool visible = (m_Filter.Severities & (1u << level)) != 0;
        // Never bridge hidden records, gaps from producer loss or truncated
        // payloads with unknown suffixes, even if their summaries are identical.
        if (m_Group && !m_CountRows.empty() && m_CountRows.back().Last + 1 == id)
        {
            const auto &prior = *std::prev(it);
            if (it->Level == prior.Level && it->Source == prior.Source &&
                it->Operation == prior.Operation && it->Context == prior.Context &&
                it->Diagnostic == prior.Diagnostic &&
                !it->Truncated && !prior.Truncated && it->Message == prior.Message)
            {
                m_CountRows.back().Last = id;
                if (visible)
                {
                    m_Rows.back().Last = id;
                    m_Visible.push_back(id);
                }
                continue;
            }
        }
        m_CountRows.push_back({id, id, level});
        ++m_Counts[level];
        if (visible)
        {
            m_Visible.push_back(id);
            m_Rows.push_back(m_CountRows.back());
        }
    }
    m_LastSequence = entries.empty() ? 0 : entries.back().Sequence;
    auto hidden = [&](auto id) { return !std::binary_search(m_Visible.begin(), m_Visible.end(), id); };
    m_Selected.erase(std::remove_if(m_Selected.begin(), m_Selected.end(), hidden), m_Selected.end());
    if (m_Detail && hidden(m_Detail))
        m_Detail = 0;
}

void ConsolePanel::ShowLatestOperation()
{
    const auto operations = m_Model->Operations();
    if (operations.empty())
        ShowMessages();
    else
        ShowOperation(operations.back().ID);
}

namespace
{
constexpr ImVec4 Error{1.f, .55f, .48f, 1.f}, Warning{1.f, .78f, .43f, 1.f};
ImVec4 Ink(unsigned level)
{
    return level >= spdlog::level::err ? Error : level == spdlog::level::warn ? Warning :
        ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}
std::string Outcome(const ConsoleOperation &op)
{
    return op.ActivationFailed ? "Built · activation failed" : ConsoleModel::OutcomeName(op.Outcome);
}
void Paragraph(std::string_view text)
{
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}
void Transcript(const std::string &text)
{
    std::string_view message(text);
    auto stack = message.find("\n   at ");
    if (stack == message.npos)
        stack = message.find("\n  at ");
    if (stack == message.npos)
        stack = message.find("\nStack trace:");
    if (stack == message.npos)
        stack = message.find("\nat ");
    Paragraph(message.substr(0, stack));
    if (stack != message.npos && ImGui::TreeNode("Stack trace"))
    {
        Paragraph(message.substr(stack + 1));
        ImGui::TreePop();
    }
}
}

void ConsolePanel::Toolbar()
{
    const float em = ImGui::GetFontSize();
    const float gap = std::round(em * .36f);
    const float pad = std::round(em * .53f);
    const float width = ImGui::GetContentRegionAvail().x;
    const auto size = [&](const std::string &s) { return ImGui::CalcTextSize(s.c_str()).x + pad * 2; };
    const auto count = [&](unsigned mask) {
        unsigned n = 0;
        for (unsigned i = 0; i < 6; ++i)
            if (mask & (1u << i))
                n += m_Counts[i];
        return std::to_string(n);
    };
    const auto label = [&](unsigned mask, const char *title) { return std::string(title) + " " + count(mask); };
    const char *units = m_Group ? "groups" : "messages";
    auto severity = [&](unsigned mask) {
        m_Filter.Severities = m_Filter.Severities == mask ? 0x3f : mask;
        m_RowsChanged = true;
        m_Jump = false;
    };
    const bool narrow = width < em * 25;
    const auto errors = label(48, narrow ? "E" : "Error");
    const auto warnings = label(8, "Warn"), info = label(7, "Info");
    const char *more = m_Filter.Active() ? "More *" : "More";
    float remaining = width - size(errors) - size(more) - 2 * gap;
    auto reserve = [&](float w) {
        if (remaining < w + gap + em * 6)
            return false;
        remaining -= w + gap;
        return true;
    };
    const bool groups = reserve(size("Group"));
    const bool levels = reserve(size(warnings) + size(info) + gap);
    const bool clear = levels && reserve(size("Clear"));
    const bool follow = clear && reserve(size("Latest"));
    const bool sources = follow && reserve(size("Sources"));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {pad, ImGui::GetStyle().FramePadding.y});
    auto button = [&](const std::string &s, const char *id, bool active, ImVec4 ink, const std::string &help) {
        ImGui::PushStyleColor(ImGuiCol_Text, ink);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? PropertyUI::Selected :
                              ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const bool clicked = ImGui::Button((s + "###" + id).c_str());
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered() || ImGui::IsItemFocused())
            ImGui::SetTooltip("%s", help.c_str());
        ImGui::SameLine(0, gap);
        return clicked;
    };
    const auto normal = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const auto chip = [&](unsigned mask, const std::string &text, const char *name, ImVec4 ink) {
        const bool active = m_Filter.Severities == mask;
        const std::string hint = active ? "Show all severities" : std::string("Show only ") + name;
        if (button(text, name, active, count(mask) == "0" ? Ink(0) : ink, hint + " · counts " + units))
            severity(mask);
    };
    chip(48, errors, "errors and critical messages", Error);
    if (levels)
    {
        chip(8, warnings, "warnings", Warning);
        chip(7, info, "info, debug and trace", normal);
    }
    if (remaining >= em * 2)
    {
        ImGui::SetNextItemWidth(remaining);
        m_RowsChanged |= ImGui::InputTextWithHint("##Search messages", "Search", &m_Filter.Search);
        PropertyUI::Help("Search retained messages, including stack traces");
        ImGui::SameLine(0, gap);
    }
    auto purge = [&] {
        m_Model->Clear();
        m_RowsChanged = true;
    };
    if (groups && button("Group", "Group repeats", m_Group, m_Group ? PropertyUI::Emerald : normal,
                         "Group consecutive repeats · select a row to browse occurrences"))
    {
        m_Group = !m_Group;
        m_RowsChanged = true;
    }
    if (sources && button("Sources", "Sources", m_Filter.Sources != 0x7f, normal, "Filter by source"))
        ImGui::OpenPopup("Sources");
    if (follow && button("Latest", "Follow latest", m_Follow, m_Follow ? PropertyUI::Emerald : normal,
                         m_Follow ? "Pause following new messages" : "Jump to latest and follow new messages"))
        m_Jump = m_Follow = !m_Follow;
    if (clear && button("Clear", "Clear messages", false, normal,
                        "Clear messages and counters. Keep Problems, operation results and pinned history."))
        purge();
    if (ImGui::Button((std::string(more) + "###Console actions").c_str()))
        ImGui::OpenPopup("Console actions");
    ImGui::PopStyleVar();
    PropertyUI::Help("Filters, copy, follow, operation history and capture settings");
    auto options = [&](unsigned &mask, int n, bool level) {
        for (int i = 0; i < n; ++i)
        {
            const char *name = level ? spdlog::level::to_string_view(static_cast<spdlog::level::level_enum>(i)).data()
                                     : ConsoleModel::SourceName(static_cast<ConsoleSource>(i));
            bool show = (mask & (1u << i)) != 0;
            if (ImGui::Checkbox(name, &show))
            {
                mask ^= 1u << i;
                m_RowsChanged = true;
            }
        }
        if (ImGui::Button("All"))
        {
            mask = (1u << n) - 1;
            m_RowsChanged = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("None"))
        {
            mask = 0;
            m_RowsChanged = true;
        }
    };
    if (ImGui::BeginPopup("Sources"))
    {
        options(m_Filter.Sources, 7, false);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Console actions"))
    {
        ImGui::TextDisabled("%zu %s · %zu of %zu retained", m_Rows.size(), units, m_Visible.size(), m_Model->Entries().size());
        if (remaining < em * 2)
            m_RowsChanged |= ImGui::InputTextWithHint("##Search", "Search", &m_Filter.Search);
        if (ImGui::MenuItem("Reset filters", nullptr, false, m_Filter.Active()))
        {
            m_Filter = {};
            m_RowsChanged = true;
            m_Operations = false;
            m_Operation = 0;
        }
        if (!levels)
        {
            if (ImGui::MenuItem(warnings.c_str(), nullptr, m_Filter.Severities == 8))
                severity(8);
            if (ImGui::MenuItem(info.c_str(), nullptr, m_Filter.Severities == 7))
                severity(7);
        }
        if (ImGui::BeginMenu("Severity"))
        {
            options(m_Filter.Severities, 6, true);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Sources"))
        {
            options(m_Filter.Sources, 7, false);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Developer detail", nullptr, &m_Filter.Diagnostics))
            m_RowsChanged = true;
        PropertyUI::Help("Include retained loading phase timings");
        if (ImGui::MenuItem("Group repeats", nullptr, &m_Group))
            m_RowsChanged = true;
        if (ImGui::MenuItem("Follow latest", nullptr, &m_Follow))
            m_Jump = m_Follow;
        ImGui::Separator();
        if (ImGui::MenuItem("Copy selected", "Cmd/Ctrl+C", false, !m_Selected.empty()))
            ImGui::SetClipboardText(m_Model->Copy(m_Filter, m_Selected).c_str());
        if (ImGui::MenuItem("Copy visible"))
            ImGui::SetClipboardText(m_Model->Copy(m_Filter).c_str());
        if (ImGui::MenuItem("Clear messages"))
            purge();
        ImGui::Separator();
        if (m_FailureCache)
        {
            if (ImGui::MenuItem("Pinned result"))
                ShowOperation(m_FailureCache->ID);
            if (ImGui::MenuItem("Dismiss failure"))
                m_Model->DismissFailure();
        }
        if (ImGui::BeginMenu("Operations", !m_OperationCache.empty()))
        {
            for (auto it = m_OperationCache.rbegin(); it != m_OperationCache.rend(); ++it)
            {
                const auto name = "#" + std::to_string(it->ID) + "  " + it->Label + " · " + Outcome(*it) +
                                  (it->ResolvedBy ? " · Resolved" : "");
                if (ImGui::MenuItem(name.c_str()))
                    ShowOperation(it->ID);
            }
            ImGui::EndMenu();
        }
        if (OpenHistory)
            OpenHistory();
        if (ImGui::BeginMenu("Native capture"))
        {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 19);
            ImGui::TextUnformatted("Minimum level for future native logs. Filters only change what you see.");
            ImGui::PopTextWrapPos();
            ImGui::SetNextItemWidth(em * 15);
            ImGui::Combo("##Capture", &CaptureLevel, "trace\0debug\0info\0warning\0error\0critical\0");
            ImGui::BeginDisabled(!CapturePreferenceAvailable);
            if (ImGui::Button("Save capture preference"))
                SaveCapture = true;
            ImGui::EndDisabled();
            if (!CapturePreferenceAvailable)
                PropertyUI::Help("Review and save the recovered preferences in Edit > Editor Preferences first.");
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
}

void ConsolePanel::Messages()
{
    const float em = ImGui::GetFontSize();
    const float height = std::round(em * 1.92f);
    const float width = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.y;
    const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1;
    if (!atBottom || (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel > 0))
        m_Follow = m_Jump;

    if (m_Rows.empty() && m_Filter.Active())
    {
        ImGui::TextDisabled("No matching messages");
        if (ImGui::Button("Reset filters"))
        {
            m_Filter = {};
            m_RowsChanged = true;
        }
    }
    auto *draw = ImGui::GetWindowDrawList();
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(m_Rows.size()), height);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &row = m_Rows[i];
            const auto &entry = *Find(row.Last);
            const bool selected = std::any_of(m_Selected.begin(), m_Selected.end(),
                [&](auto id) { return id >= row.First && id <= row.Last; });
            const auto pos = ImGui::GetCursorScreenPos();
            const auto count = row.Last - row.First + 1;
            const auto suffix = count > 1 ? "×" + std::to_string(count) : std::string{};
            ImGui::PushID(std::to_string(row.First).c_str());
            if (ImGui::Selectable("##Message", selected, 0, {width, height - spacing}))
            {
                const bool add = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper;
                if (!add)
                    m_Selected.clear();
                if (add && selected)
                {
                    m_Selected.erase(std::remove_if(m_Selected.begin(), m_Selected.end(),
                        [&](auto id) { return id >= row.First && id <= row.Last; }), m_Selected.end());
                    m_Detail = m_Selected.empty() ? 0 : m_Selected.back();
                }
                else
                {
                    m_Selected.push_back(row.Last);
                    m_Detail = row.Last;
                }
                m_Follow = m_Jump = false;
            }
            if (ImGui::BeginPopupContextItem("Record actions"))
            {
                if (ImGui::MenuItem("Copy message"))
                    ImGui::SetClipboardText(entry.Message.c_str());
                if (count > 1 && ImGui::MenuItem("Show individual messages"))
                {
                    m_Group = false;
                    m_RowsChanged = true;
                }
                ImGui::EndPopup();
            }
            const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const auto ink = ImGui::GetColorU32(Ink(row.Level));
            const float y = pos.y + std::round((height - spacing - em) * .5f);
            float x = pos.x + em * .36f;
            const char *kind = row.Level >= 4 ? "Error" : row.Level == 3 ? "Warn" :
                               row.Level == 2 ? "Info" : row.Level == 1 ? "Debug" : "Trace";
            if (width >= em * 41)
            {
                draw->AddText({x, y}, muted, ConsoleModel::Timestamp(entry.Time).substr(0, 8).c_str());
                x += em * 4.5f;
            }
            draw->AddText({x, y}, ink, kind);
            x += em * 3.45f;
            if (width >= em * 31)
            {
                draw->AddText({x, y}, muted, ConsoleModel::SourceName(entry.Source));
                x += em * 5.25f;
            }
            float right = pos.x + width - em * .45f;
            if (count > 1)
            {
                right -= ImGui::CalcTextSize(suffix.c_str()).x;
                draw->AddText({right, y}, selected ? ImGui::GetColorU32(PropertyUI::Emerald) : ImGui::GetColorU32(ImGuiCol_Text),
                              suffix.c_str());
                right -= em * .7f;
            }
            // Clip the first line only. Render the retained UTF-8 verbatim below.
            std::string_view line(entry.Message);
            line = line.substr(0, line.find_first_of("\r\n"));
            if (line.empty())
                line = "(empty line)";
            if (x < right)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, row.Level >= 3 ? Ink(row.Level) : ImGui::GetStyleColorVec4(ImGuiCol_Text));
                ImGui::RenderTextEllipsis(draw, {x, y}, {right, y + em}, right, right, line.data(),
                                          line.data() + line.size(), nullptr);
                ImGui::PopStyleColor();
            }
            ImGui::PopID();
        }
    if (m_Jump || (m_Follow && atBottom))
    {
        ImGui::SetScrollY(ImGui::GetCursorPosY());
        m_Jump = false;
    }
}

void ConsolePanel::BrowseOccurrence(uint64_t next)
{
    // Moving onto an already selected occurrence must not collapse a multi-selection.
    if (std::find(m_Selected.begin(), m_Selected.end(), next) == m_Selected.end())
    {
        auto current = std::find(m_Selected.begin(), m_Selected.end(), m_Detail);
        if (current != m_Selected.end())
            *current = next;
    }
    m_Detail = next;
}

void ConsolePanel::Details()
{
    const auto *entry = Find(m_Detail);
    if (!entry)
        return;
    auto row = std::lower_bound(m_Rows.begin(), m_Rows.end(), m_Detail,
                                [](const auto &r, auto id) { return r.Last < id; });
    if (row == m_Rows.end())
        return;
    ImGui::PushID("Occurrence");
    if (ImGui::Button("Back"))
        m_Detail = 0;
    ImGui::SameLine();
    if (ImGui::Button("Copy"))
        ImGui::SetClipboardText(m_Model->Copy(m_Filter, {entry->Sequence}).c_str());
    const auto time = ConsoleModel::Timestamp(entry->Time, true) + " · +" +
                      std::to_string(entry->Elapsed.count()) + " ms";
    PropertyUI::Help(("Copy this occurrence with metadata · " + time).c_str());
    if (m_Detail && row->Last > row->First)
    {
        const auto index = m_Detail - row->First + 1;
        const auto counter = std::to_string(index) + " / " + std::to_string(row->Last - row->First + 1);
        const float needed = ImGui::CalcTextSize(counter.c_str()).x + 2 * ImGui::GetFrameHeight() +
                             3 * ImGui::GetStyle().ItemSpacing.x;
        if (ImGui::GetItemRectMax().x + needed <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
            ImGui::SameLine();
        auto arrow = [&](int step) {
            const bool enabled = step < 0 ? m_Detail > row->First : m_Detail < row->Last;
            ImGui::BeginDisabled(!enabled);
            if (ImGui::ArrowButton(step < 0 ? "Previous occurrence" : "Next occurrence",
                                   step < 0 ? ImGuiDir_Left : ImGuiDir_Right))
            {
                BrowseOccurrence(m_Detail + step);
                entry = Find(m_Detail);
            }
            ImGui::EndDisabled();
            PropertyUI::Help(step < 0 ? "Previous occurrence" : "Next occurrence");
        };
        arrow(-1);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(counter.c_str());
        ImGui::SameLine();
        arrow(1);
    }
    ImGui::PopID();
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(Ink(entry->Level), "%s · %s · %s · #%llu",
                       spdlog::level::to_string_view(entry->Level).data(),
                       ConsoleModel::SourceName(entry->Source), ConsoleModel::Timestamp(entry->Time).c_str(),
                       static_cast<unsigned long long>(entry->Sequence));
    ImGui::PopTextWrapPos();
    Transcript(entry->Message);
    if (entry->Operation)
    {
        if (ImGui::Button(("Operation #" + std::to_string(entry->Operation)).c_str()))
            ShowOperation(entry->Operation);
        if (const auto *op = Result(entry->Operation); op && ScriptLink)
            ScriptLink(*op, entry->Message);
    }

}

void ConsolePanel::OperationDetails(const ConsoleOperation &operation)
{
    const auto *detail = &operation;
    if (ImGui::Button("Back to Console"))
        ShowMessages();
    Paragraph(detail->Label + " · " + Outcome(*detail));
    const auto elapsed = detail->Outcome == ToolOutcome::Running
                             ? std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - detail->ClockStart)
                             : detail->Elapsed;
    ImGui::TextWrapped("Operation #%llu · %.1f seconds", static_cast<unsigned long long>(detail->ID),
                       elapsed.count() / 1000.0);
    if (detail->Outcome == ToolOutcome::Running)
        Paragraph(detail->Stage);
    ImGui::Separator();
    if (detail->ResolvedBy)
        ImGui::TextColored(PropertyUI::Emerald, "Resolved by retry #%llu", static_cast<unsigned long long>(detail->ResolvedBy));
    if (ScriptLink) ScriptLink(*detail, detail->Diagnostic);
    if (SetupOperationLink) SetupOperationLink(*detail);
    if (ImGui::Button("View messages"))
    {
        m_Filter.Operation = detail->ID;
        m_Operations = false;
        m_RowsChanged = true;
    }
    PropertyUI::WrapButton("Copy result");
    if (ImGui::Button("Copy result"))
        ImGui::SetClipboardText((detail->Label + " (#" + std::to_string(detail->ID) + ") — " +
                                 Outcome(*detail) + "\nProject: " +
                                 detail->Project + "\nTool arguments: " + detail->Command +
                                 "\nExit: " + std::to_string(detail->ExitCode) +
                                 "\nStarted: " + ConsoleModel::Timestamp(detail->Start, true) +
                                 "\n" + detail->Diagnostic + "\nArtifacts: " + detail->Artifact)
                                    .c_str());
    if (!detail->Artifact.empty())
    {
        ImGui::TextWrapped("Artifacts: %s", detail->Artifact.c_str());
        std::error_code error;
        const auto folder = std::filesystem::u8path(detail->Artifact);
        if (m_CheckedArtifact != detail->Artifact)
        {
            m_CheckedArtifact = detail->Artifact;
            m_ArtifactFolder = folder;
            if (folder.is_absolute() && std::filesystem::is_regular_file(folder, error))
                m_ArtifactFolder = folder.parent_path();
            m_FolderExists = m_ArtifactFolder.is_absolute() &&
                             std::filesystem::is_directory(m_ArtifactFolder, error);
        }
        const bool exists = m_FolderExists;
        ImGui::BeginDisabled(!exists);
        if (ImGui::Button("Open output folder"))
        {
            m_FolderExists = std::filesystem::is_directory(m_ArtifactFolder, error);
            if (!m_FolderExists || !FileDialogs::OpenPath(m_ArtifactFolder.generic_u8string()))
                Log::GetClientLogger()->log(spdlog::source_loc{"Authoring", 0, ""},
                                            spdlog::level::err, "Cannot open output folder: {}",
                                            detail->Artifact);
        }
        ImGui::EndDisabled();
        if (!exists)
            PropertyUI::Help("The artifact folder is missing or unavailable; copy its recorded "
                             "location instead.");
    }
    Transcript(detail->Diagnostic);
    if (ImGui::TreeNode("Operation diagnostics"))
    {
        ImGui::TextWrapped("Project: %s\nSDK: %s\nPython: %s\nTool arguments: %s\nStarted: %s",
                           detail->Project.c_str(), detail->SDK.c_str(),
                           detail->EffectivePython.c_str(), detail->Command.c_str(),
                           ConsoleModel::Timestamp(detail->Start, true).c_str());
        ImGui::TextWrapped("Python selection: %s | override: %s", detail->PythonSource.c_str(),
                           detail->Python.empty() ? "Automatic" : detail->Python.c_str());
        if (detail->Outcome != ToolOutcome::Running)
            ImGui::TextWrapped("Ended: %s | exit %d",
                               ConsoleModel::Timestamp(detail->End, true).c_str(), detail->ExitCode);

        ImGui::TreePop();
    }
}

void ConsolePanel::Render()
{
    if (!Visible)
        return;
    // Renaming a window changes its ImGui hash (even with ###). Migrate only
    // this panel's saved settings, once, without rebuilding docks or writing ini.
    const auto id = ImHashStr("Console");
    if (!ImGui::FindWindowByID(id) && !ImGui::FindWindowSettingsByID(id))
    {
        if (const auto *old = ImGui::FindWindowSettingsByID(ImHashStr("Output")))
        {
            const auto previous = *old;
            auto *settings = ImGui::CreateNewWindowSettings("Console");
            *settings = previous;
            settings->ID = id;
            settings->WantDelete = false;
            if (auto *dock = ImGui::DockBuilderGetNode(previous.DockId))
                if (dock->SelectedTabId == previous.ID)
                    dock->SelectedTabId = id;
        }
        else if (auto *stats = ImGui::FindWindowByName("Stats"); stats && stats->DockId)
        {
            // Same first-use placement as Output; existing Console layouts win.
            ImGui::SetNextWindowDockID(stats->DockId, ImGuiCond_FirstUseEver);
        }
    }
    if (m_RevealRequested)
    {
        if (!ImGui::GetTopMostPopupModal())
            ImGui::SetNextWindowFocus();
        m_RevealRequested = false;
    }
    ImGui::SetNextWindowSize({620, 300}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Console", &Visible, ImGuiWindowFlags_NoFocusOnAppearing))
    {
        ImGui::End();
        return;
    }
    if (m_Revision != m_Model->Revision())
    {
        m_Revision = m_Model->Revision();
        m_OperationCache = m_Model->Operations();
        m_FailureCache = m_Model->LatestFailure();
        m_CheckedArtifact.clear();
    }
    RefreshRows(false);
    Toolbar();
    if (m_RowsChanged)
        RefreshRows(false);

    const auto dropped = m_Model->Dropped(), truncated = m_Model->Truncated();
    if (dropped || truncated)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(Warning, "Dropped %llu · Truncated %llu", static_cast<unsigned long long>(dropped),
                           static_cast<unsigned long long>(truncated));
        ImGui::PopTextWrapPos();
    }
    if (ExitRequested)
    {
        ImGui::TextWrapped("Exit requested. Compiler and export jobs finish before closing.");
        if (ImGui::Button("Keep editor open"))
            CancelExit = true;
    }
    if (m_Operations)
    {
        ImGui::PushID(std::to_string(m_Operation).c_str());
        ImGui::BeginChild("Result", {0, 0});
        if (const auto *op = Result(m_Operation))
            OperationDetails(*op);
        else
        {
            ImGui::TextWrapped("This result is no longer retained.");
            if (ImGui::Button("View messages"))
                m_Operations = false;
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
    else
    {
        if (m_Filter.Operation)
        {
            if (ImGui::SmallButton(("Result #" + std::to_string(m_Filter.Operation)).c_str()))
                ShowOperation(m_Filter.Operation);
            PropertyUI::WrapButton("All messages");
            if (ImGui::SmallButton("All messages"))
                ShowMessages();
        }
        else if (m_FailureCache)
        {
            const auto &op = *m_FailureCache;
            const auto summary = op.ResolvedBy ? "Resolved by retry #" + std::to_string(op.ResolvedBy)
                                               : "Pinned · " + Outcome(op);
            ImGui::PushStyleColor(ImGuiCol_Text, op.ResolvedBy ? PropertyUI::Emerald : Ink(0));
            if (ImGui::SmallButton((summary + "###Pinned result").c_str()))
                ShowOperation(op.ID);
            ImGui::PopStyleColor();
            PropertyUI::Help(op.Label.c_str());
        }
        if (DocumentProblems)
            DocumentProblems();
        const auto em = ImGui::GetFontSize();
        const float height = ImGui::GetContentRegionAvail().y;
        const bool split = m_Detail && height >= em * 13;
        const bool list = !m_Detail || split;
        if (list)
        {
            const float size = split ? std::round(height * m_ListFraction) : 0;
            ImGui::BeginChild("Messages", {0, size});
            Messages();
            ImGui::EndChild();
        }
        if (split)
        {
            const auto pos = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::InvisibleButton("Resize message detail", {w, em * .42f});
            const bool highlight = ImGui::IsItemActive() || ImGui::IsItemHovered();
            if (highlight)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (ImGui::IsItemActive())
                m_ListFraction = std::clamp(m_ListFraction + ImGui::GetIO().MouseDelta.y / height, .22f, .7f);
            ImGui::GetWindowDrawList()->AddRectFilled({pos.x + w * .4f, pos.y}, {pos.x + w * .6f, pos.y + em * .22f},
                ImGui::GetColorU32(highlight ? PropertyUI::Emerald : ImGui::GetStyleColorVec4(ImGuiCol_Border)), em);
        }
        if (m_Detail && (split || !list))
        {
            ImGui::BeginChild("Message detail", {0, 0}, true);
            if (m_Detail != m_LastDetail)
                ImGui::SetScrollY(0);
            m_LastDetail = m_Detail;
            Details();
            ImGui::EndChild();
        }
    }
    if (!m_Operations && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() && !m_Selected.empty() &&
        (ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper) && ImGui::IsKeyPressed(ImGuiKey_C, false))
        ImGui::SetClipboardText(m_Model->Copy(m_Filter, m_Selected).c_str());
    ImGui::End();
}
} // namespace Hazel

/***************************************************************
 * This source files comes from the xLights project
 * https://www.xlights.org
 * https://github.com/xLightsSequencer/xLights
 * See the github commit history for a record of contributing
 * developers.
 * Copyright claimed based on commit dates recorded in Github
 * License: https://github.com/xLightsSequencer/xLights/blob/master/License.txt
 **************************************************************/

#include "ClaudeCommandBar.h"

#include "ClaudeCodeRunner.h"
#include "../xLightsMain.h"
#include "render/SequenceFile.h"
#include "utils/UtilFunctions.h"

#include <wx/aui/aui.h>
#include <wx/button.h>
#include <wx/config.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/textfile.h>

#include <log.h>

namespace {
// Sent once, at the start of a conversation (Claude Code keeps it for
// --resume). No double quotes or percent signs: on Windows an npm-installed
// claude.cmd goes through cmd.exe.
const char* kSystemPrompt =
    "You are running inside xLights, the Christmas and holiday light show sequencer, started from the command bar at the "
    "bottom of its main window. The user types short directions; carry them out in xLights with the tools of the xlights "
    "MCP server, which act live on the show folder and the sequence open on screen. Reply briefly in plain text: say what "
    "you changed, and ask when a direction is unclear or would overwrite a lot of existing work.\n"
    "\n"
    "Working rules:\n"
    "- Before editing, call requestEditSession with client Claude and a short purpose (add layout true when you will change "
    "models in the layout), poll getEditSession until it is approved, then pass the session token with every edit. The user "
    "sees your work in the agent bar and can undo only your steps; endEditSession when the job is done.\n"
    "- Look before you change: getOpenSequence, getSequenceSummary, getRows, getLayout, getModelInfo, getTimingTracks, "
    "getSongStructure, getAudioFeatures, findEffects, describeEffect. Use exact effect setting keys from describeEffect.\n"
    "- Match the existing sequence: reuse its effect types, palettes, layer use, intensity and timing (effects start and end "
    "on its timing marks or beats), and follow the song structure and energy of the music.\n"
    "- Each edit command is one undo step; prefer one editEffects call with many effects over many small calls.\n"
    "- Check your work visually with exportFrame or exportClip when it helps, and say if something looks wrong.\n"
    "- Never save, render or upload unless asked.\n"
    "\n"
    "Common jobs:\n"
    "- Mapping a sequence (importing another sequence, .xsq / .xsqz / .zip): previewImport the file, build the mapping from "
    "source rows to this layout by matching model type, size, node count and role (not only by name; use the suggestions as "
    "a start), show the user the planned mapping and the targets left empty, then importSequence with that mapping once they "
    "agree. Offer convertRender when model types differ.\n"
    "- Moving heads: describeModelType DmxMovingHead and getModelInfo for the fixture channels, then add Moving Head effects "
    "whose pan, tilt, colour and dimmer follow the beats, sections and energy of the song and the style of the other props.\n"
    "- Adding new models to a sequence: addRows to bring the model into the sequence if needed, find props of a similar type "
    "or position, and give the new model effects in the same style and timing (copyEffects then adjust, or new editEffects), "
    "so it looks like it was always part of the show.\n"
    "Files: the working folder is the show folder; the Read, Glob and Grep tools can look for sequences there, and Write "
    "and Edit can create or change files inside it only (such as CLAUDE.md). Never edit .xsq, .xml or other xLights files "
    "directly; change the show through the xlights tools. Ask the user for the path of a file outside the show folder.";

const wxColour kStatusGrey(0x80, 0x80, 0x80);
} // namespace

ClaudeCommandBar::ClaudeCommandBar(wxWindow* parent, xLightsFrame* frame) :
    wxPanel(parent, wxID_ANY), _frame(frame), _runner(std::make_unique<ClaudeCodeRunner>()) {
    auto* top = new wxBoxSizer(wxVERTICAL);

    _log = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(-1, FromDIP(140)),
                          wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2 | wxTE_WORDWRAP);
    _log->Hide();
    top->Add(_log, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(2));

    auto* row = new wxBoxSizer(wxHORIZONTAL);
    auto* label = new wxStaticText(this, wxID_ANY, "Claude:");
    row->Add(label, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
    _input = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    _input->SetHint("Tell Claude what to do, e.g. map Rudolph.xsqz onto my layout, or add moving heads to the chorus");
    row->Add(_input, 1, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _send = new wxButton(this, wxID_ANY, "Send", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    row->Add(_send, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _stop = new wxButton(this, wxID_ANY, "Stop", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    row->Add(_stop, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _newChat = new wxButton(this, wxID_ANY, "New Chat", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    _newChat->SetToolTip("Start a new conversation (Claude forgets the earlier requests)");
    row->Add(_newChat, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _toggleLog = new wxButton(this, wxID_ANY, "Show Log", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    row->Add(_toggleLog, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _status = new wxStaticText(this, wxID_ANY, wxEmptyString);
    _status->SetForegroundColour(kStatusGrey);
    row->Add(_status, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
    top->Add(row, 0, wxEXPAND);

    SetSizer(top);

    // Keep typing in the bar away from the frame's char hook, which would run
    // sequencer / layout key bindings (arrows, Ctrl+C / V / Z, Delete...).
    // The command palette shortcut still reaches it.
    auto keepKeys = [](wxKeyEvent& e) {
        if (e.GetKeyCode() == 'K' && (e.ControlDown() || e.CmdDown()) && e.ShiftDown() && !e.AltDown()) {
            e.Skip();
            return;
        }
        e.DoAllowNextEvent();
    };
    _input->Bind(wxEVT_CHAR_HOOK, keepKeys);
    _log->Bind(wxEVT_CHAR_HOOK, keepKeys);
    _input->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { OnSend(); });
    _send->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnSend(); });
    _stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnStop(); });
    _newChat->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnNewChat(); });
    _toggleLog->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnToggleLog(); });
    UpdateButtons();
}

ClaudeCommandBar::~ClaudeCommandBar() = default;

void ClaudeCommandBar::FocusInput() {
    _input->SetFocus();
}

void ClaudeCommandBar::UpdateButtons() {
    const bool running = _runner->IsRunning();
    _send->Enable(!running);
    _stop->Enable(running);
    _newChat->Enable(!running && !_sessionId.empty());
    _status->SetLabel(running ? "Claude is working..." : wxString());
    Layout();
}

void ClaudeCommandBar::ShowLog(bool show) {
    if (_log->IsShown() == show) {
        return;
    }
    _log->Show(show);
    _toggleLog->SetLabel(show ? "Hide Log" : "Show Log");
    wxAuiPaneInfo& pane = _frame->MainAuiManager->GetPane(PaneName());
    if (pane.IsOk()) {
        const int h = GetSizer()->GetMinSize().GetHeight();
        pane.MinSize(wxSize(-1, h)).BestSize(wxSize(-1, h));
        _frame->MainAuiManager->Update();
    }
    Layout();
}

void ClaudeCommandBar::OnToggleLog() {
    ShowLog(!_log->IsShown());
}

void ClaudeCommandBar::Append(const wxString& text) {
    ShowLog(true);
    _log->AppendText(text);
    if (!text.EndsWith("\n")) {
        _log->AppendText("\n");
    }
}

bool ClaudeCommandBar::EnsureAutomationServer() {
    if (_frame->XFadePort() > 0 && _frame->_automationServer != nullptr) {
        return true;
    }
    if (wxMessageBox("Claude works on xLights through its automation (MCP) server, which is turned off.\n\n"
                     "Turn it on now? It only answers programs on this computer unless you allow others in Preferences.",
                     "Claude", wxYES_NO | wxICON_QUESTION, this) != wxYES) {
        return false;
    }
    _frame->SetXFadePort(1);
    if (_frame->XFadePort() == 0) {
        _frame->SetXFadePort(2);
    }
    if (_frame->XFadePort() == 0) {
        wxMessageBox("Couldn't start the automation server: both of its ports are in use (another xLights may be running).",
                     "Claude", wxOK | wxICON_ERROR, this);
        return false;
    }
    wxConfigBase::Get()->Write("xFadePort", _frame->XFadePort());
    return true;
}

std::string ClaudeCommandBar::WriteMcpConfig() {
    nlohmann::json cfg;
    cfg["mcpServers"]["xlights"]["type"] = "http";
    cfg["mcpServers"]["xlights"]["url"] = "http://127.0.0.1:" + std::to_string(GetxFadePort(_frame->XFadePort())) + "/mcp";
    wxFileName fn(wxStandardPaths::Get().GetTempDir(), "xlights-claude-mcp.json");
    wxFile f;
    if (!f.Create(fn.GetFullPath(), true) || !f.Write(wxString::FromUTF8(cfg.dump(2)))) {
        return "";
    }
    return fn.GetFullPath().ToStdString();
}

std::string ClaudeCommandBar::ContextLine() const {
    std::string ctx = "[xLights: show folder " + xLightsFrame::CurrentDir.ToStdString();
    if (xLightsFrame::CurrentSeqXmlFile != nullptr) {
        ctx += "; open sequence " + xLightsFrame::CurrentSeqXmlFile->GetFullPath();
    } else {
        ctx += "; no sequence open";
    }
    ctx += "]\n";
    return ctx;
}

void ClaudeCommandBar::OnSend() {
    if (_runner->IsRunning()) {
        return;
    }
    const wxString text = _input->GetValue().Trim().Trim(false);
    if (text.IsEmpty()) {
        return;
    }
    if (!EnsureAutomationServer()) {
        return;
    }
    const std::string mcpConfig = WriteMcpConfig();
    if (mcpConfig.empty()) {
        Append("Couldn't write the MCP settings file to the temp folder.");
        return;
    }

    const std::string showDir = xLightsFrame::CurrentDir.ToStdString();
    if (!_sessionId.empty() && showDir != _sessionShowDir) {
        _sessionId.clear(); // a conversation belongs to the folder it ran in
    }

    std::vector<std::string> args = {
        "-p", "--output-format", "stream-json", "--verbose",
        "--mcp-config", mcpConfig, "--strict-mcp-config",
        "--tools", "Read,Glob,Grep,Write,Edit",
        "--allowedTools", "mcp__xlights,Read,Glob,Grep",
        // Writes and edits are approved only inside the working directory (the
        // show folder); anything else would need a prompt, which -p refuses.
        "--permission-mode", "acceptEdits",
    };
    wxString model;
    wxConfigBase::Get()->Read("ClaudeCodeModel", &model, "");
    if (!model.IsEmpty()) {
        args.push_back("--model");
        args.push_back(model.ToStdString());
    }
    if (_sessionId.empty()) {
        args.push_back("--append-system-prompt");
        args.push_back(kSystemPrompt);
    } else {
        args.push_back("--resume");
        args.push_back(_sessionId);
    }

    ClaudeCodeRunner::Callbacks cb;
    cb.onEvent = [this](const nlohmann::json& j) { HandleEvent(j); };
    cb.onText = [this](const std::string& s) { Append(wxString::FromUTF8(s)); };
    cb.onStderr = [this](const std::string& s) { _stderr += s + "\n"; };
    cb.onExit = [this](int code) { CallAfter([this, code]() { Finished(code); }); };

    _stderr.clear();
    _gotResult = false;
    std::string error;
    Append("\n> " + text);
    if (!_runner->Start(args, ContextLine() + text.ToStdString(wxConvUTF8), showDir, cb, error)) {
        Append(wxString::FromUTF8(error));
        UpdateButtons();
        return;
    }
    _sessionShowDir = showDir;
    _input->Clear();
    UpdateButtons();
}

void ClaudeCommandBar::OnStop() {
    _runner->Stop();
    Append("(stopping)");
}

void ClaudeCommandBar::OnNewChat() {
    _sessionId.clear();
    _log->Clear();
    UpdateButtons();
}

void ClaudeCommandBar::HandleEvent(const nlohmann::json& j) {
    const std::string type = j.value("type", "");
    if (j.contains("session_id") && j["session_id"].is_string()) {
        _sessionId = j["session_id"].get<std::string>();
    }
    if (type == "system" && j.value("subtype", "") == "init") {
        if (j.contains("mcp_servers") && j["mcp_servers"].is_array()) {
            for (const auto& s : j["mcp_servers"]) {
                if (s.value("name", "") == "xlights" && s.value("status", "") != "connected") {
                    Append("Claude couldn't connect to xLights' automation server (" + s.value("status", "") + ").");
                }
            }
        }
    } else if (type == "assistant" && j.contains("message")) {
        const auto& content = j["message"].value("content", nlohmann::json::array());
        for (const auto& c : content) {
            const std::string ct = c.value("type", "");
            if (ct == "text") {
                Append(wxString::FromUTF8(c.value("text", "")));
            } else if (ct == "tool_use") {
                std::string name = c.value("name", "");
                if (name.rfind("mcp__xlights__", 0) == 0) {
                    name = name.substr(14);
                }
                _status->SetLabel("Claude: " + wxString::FromUTF8(name) + "...");
                Layout();
                Append("  - " + wxString::FromUTF8(name));
            }
        }
    } else if (type == "result") {
        _gotResult = true;
        if (j.value("is_error", false)) {
            Append("Claude stopped with an error: " + wxString::FromUTF8(j.value("result", j.value("subtype", std::string()))));
        }
    }
}

void ClaudeCommandBar::Finished(int code) {
    if (!_gotResult) {
        if (!_stderr.empty()) {
            Append(wxString::FromUTF8(_stderr));
        }
        if (_stderr.find("login") != std::string::npos || _stderr.find("auth") != std::string::npos) {
            Append("Claude Code isn't signed in on this computer: open a terminal, run claude, and sign in with your Claude account.");
        } else if (code != 0) {
            Append(wxString::Format("Claude Code ended without an answer (exit code %d).", code));
        }
    }
    UpdateButtons();
    _input->SetFocus();
}

// xLightsFrame's side: the pane and its Tools menu entries.

void xLightsFrame::CreateClaudeBar(wxMenu* toolsMenu) {
    _claudeBar = new ClaudeCommandBar(this, this);
    const int h = _claudeBar->GetSizer()->GetMinSize().GetHeight();
    MainAuiManager->AddPane(_claudeBar, wxAuiPaneInfo()
                                            .Name(ClaudeCommandBar::PaneName())
                                            .Caption("Claude")
                                            .CaptionVisible(false)
                                            .Bottom()
                                            .Row(1) // inside the status bar, which is row 0
                                            .Layer(0)
                                            .MinSize(wxSize(-1, h))
                                            .BestSize(wxSize(-1, h))
                                            .CloseButton(false)
                                            .Floatable(false)
                                            .PaneBorder(false));
    if (toolsMenu != nullptr) {
        _claudeBarMenuItem = toolsMenu->AppendCheckItem(wxID_ANY, "Claude Bar",
                                                        "Show the bar for giving Claude directions, along the bottom of the window");
        _claudeBarMenuItem->Check(true);
        Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
            ShowClaudeBar(e.IsChecked());
            if (e.IsChecked()) _claudeBar->FocusInput();
        }, _claudeBarMenuItem->GetId());
        wxMenuItem* settings = toolsMenu->Append(wxID_ANY, "Claude Code Settings...",
                                                 "Where the claude program is and which model it uses");
        Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnClaudeCodeSettings(); }, settings->GetId());
    }
    MainAuiManager->Update();
}

void xLightsFrame::ShowClaudeBar(bool show) {
    if (_claudeBar == nullptr) {
        return;
    }
    wxAuiPaneInfo& pane = MainAuiManager->GetPane(ClaudeCommandBar::PaneName());
    if (!pane.IsOk()) {
        return;
    }
    pane.Show(show);
    MainAuiManager->Update();
    if (_claudeBarMenuItem != nullptr) {
        _claudeBarMenuItem->Check(show);
    }
    wxConfigBase::Get()->Write("ClaudeBarVisible", show);
}

void xLightsFrame::OnClaudeCodeSettings() {
    wxConfigBase* config = wxConfigBase::Get();
    wxString path;
    config->Read("ClaudeCodePath", &path, "");
    const std::string found = ClaudeCodeRunner::FindClaudeExecutable();
    wxString msg = "Path of the claude program. Leave empty to find it automatically";
    msg += found.empty() ? wxString(" (not found on this computer).") : wxString(" (found: " + wxString::FromUTF8(found) + ").");
    wxTextEntryDialog pathDlg(this, msg, "Claude Code Settings", path);
    if (pathDlg.ShowModal() != wxID_OK) {
        return;
    }
    config->Write("ClaudeCodePath", pathDlg.GetValue().Trim().Trim(false));

    wxString model;
    config->Read("ClaudeCodeModel", &model, "");
    wxTextEntryDialog modelDlg(this, "Model for Claude to use (for example opus, sonnet or fable). Leave empty for Claude Code's default.",
                               "Claude Code Settings", model);
    if (modelDlg.ShowModal() == wxID_OK) {
        config->Write("ClaudeCodeModel", modelDlg.GetValue().Trim().Trim(false));
    }
}

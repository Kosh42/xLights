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
#include <wx/base64.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/config.h>
#include <wx/datetime.h>
#include <wx/dcbuffer.h>
#include <wx/utils.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/textfile.h>

#include <log.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <iterator>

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
    "- The user may paste pictures (screenshots of xLights, often marked up) with a message: use them to see which models, "
    "effects or times they mean.\n"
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

std::string AutomationSafeDump(const nlohmann::json& j) {
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// Claude Code's aliases follow the newest model of each kind, so they don't go stale.
// Fable is left out: in -p mode Claude Code bills it to usage credits without asking.
struct ModelChoice {
    const char* label;
    const char* value; // "" = Claude Code's default
    const char* tip;
};
const ModelChoice kModels[] = {
    { "Default model", "", "The model Claude Code uses by default on your plan" },
    { "Haiku", "haiku", "Fastest and lightest on your usage; fine for small, clear jobs" },
    { "Sonnet", "sonnet", "Good balance for most sequencing work" },
    { "Opus", "opus", "Most capable, uses your plan's limits fastest" },
};
const char* const kEfforts[] = { "", "low", "medium", "high" };
const char* const kEffortLabels[] = { "Default effort", "Low effort", "Medium effort", "High effort" };

const wxColour kStatusGrey(0x80, 0x80, 0x80);
const wxColour kIdleGreen(0x2E, 0x9E, 0x44);
const wxColour kWorkingAmber(0xE0, 0x8A, 0x00);
constexpr int kMaxImages = 5;
// The API scales larger images down anyway; sending them smaller keeps the request light.
constexpr int kMaxImageSide = 1568;
} // namespace

// Two small gauges, "5h" and "wk", for the plan's 5-hour and weekly usage limits.
// The numbers come only from the rate_limit_event messages Claude Code itself
// prints in its stream-json output; nothing here talks to Claude's servers.
class ClaudeUsageMeter : public wxWindow {
public:
    struct Window {
        double used = -1;         // 0..1, or -1 when Claude Code hasn't reported it
        std::string status;       // allowed / allowed_warning / rejected
        long long resetsAt = 0;   // unix seconds
    };

    explicit ClaudeUsageMeter(wxWindow* parent) :
        wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Load("ClaudeUsage5h", _windows[0]);
        Load("ClaudeUsageWeek", _windows[1]);
        Bind(wxEVT_PAINT, &ClaudeUsageMeter::OnPaint, this);
        Bind(wxEVT_LEFT_UP, [](wxMouseEvent&) { wxLaunchDefaultBrowser("https://claude.ai/settings/usage"); });
        SetCursor(wxCursor(wxCURSOR_HAND));
        UpdateTip();
    }

    wxSize DoGetBestSize() const override {
        return wxSize(FromDIP(2 * (kLabel + kBar) + kGap), FromDIP(18));
    }

    // index 0 = 5-hour, 1 = weekly
    void Set(int index, double used, const std::string& status, long long resetsAt) {
        Window& w = _windows[index];
        if (used >= 0) {
            w.used = used > 1.0 ? used / 100.0 : used; // a fraction; tolerate a percentage
        } else if (resetsAt != w.resetsAt) {
            w.used = -1; // new window with no figure yet
        }
        if (!status.empty()) {
            w.status = status;
        }
        if (resetsAt > 0) {
            w.resetsAt = resetsAt;
        }
        Save(index == 0 ? "ClaudeUsage5h" : "ClaudeUsageWeek", w);
        UpdateTip();
        Refresh();
    }

    void Refresh(bool eraseBackground = true, const wxRect* rect = nullptr) override {
        const long long now = (long long)std::time(nullptr);
        for (auto& w : _windows) {
            if (w.resetsAt > 0 && w.resetsAt < now) {
                w = Window(); // that window has reset; wait for a fresh figure
            }
        }
        wxWindow::Refresh(eraseBackground, rect);
    }

    void UpdateTip() {
        wxString tip = Describe("5-hour limit", _windows[0]) + "\n" + Describe("Weekly limit", _windows[1]) +
                       "\nFigures come from Claude Code after each request. Click to open your usage page.";
        SetToolTip(tip);
    }

private:
    static constexpr int kLabel = 16;
    static constexpr int kBar = 36;
    static constexpr int kGap = 8;

    static wxString Describe(const wxString& name, const Window& w) {
        wxString s = name + ": ";
        if (w.used >= 0) {
            s += wxString::Format("%d%% used", (int)std::lround(w.used * 100));
        } else if (w.status == "rejected") {
            s += "limit reached";
        } else if (w.status == "allowed_warning") {
            s += "getting close";
        } else if (!w.status.empty()) {
            s += "OK (Claude Code didn't give a percentage)";
        } else {
            s += "not reported yet";
        }
        if (w.resetsAt > 0) {
            s += ", resets " + wxDateTime((time_t)w.resetsAt).Format("%a %H:%M");
        }
        return s;
    }

    static wxColour ColourFor(const Window& w) {
        if (w.status == "rejected" || w.used >= 0.9) {
            return wxColour(0xD0, 0x30, 0x30);
        }
        if (w.status == "allowed_warning" || w.used >= 0.7) {
            return wxColour(0xE0, 0x8A, 0x00);
        }
        return wxColour(0x2E, 0x9E, 0x44);
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        dc.SetFont(GetFont().Smaller());
        const wxSize sz = GetClientSize();
        const int barH = FromDIP(8);
        int x = 0;
        const char* labels[] = { "5h", "wk" };
        for (int i = 0; i < 2; ++i) {
            const Window& w = _windows[i];
            const wxColour c = ColourFor(w);
            dc.SetTextForeground(w.status.empty() && w.used < 0 ? wxColour(0x80, 0x80, 0x80) : c);
            const wxSize ts = dc.GetTextExtent(labels[i]);
            dc.DrawText(labels[i], x, (sz.y - ts.y) / 2);
            x += FromDIP(kLabel);
            const wxRect r(x, (sz.y - barH) / 2, FromDIP(kBar), barH);
            dc.SetPen(wxPen(wxColour(0x80, 0x80, 0x80)));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRectangle(r);
            double fill = w.used;
            if (fill < 0 && w.status == "rejected") {
                fill = 1.0;
            }
            if (fill > 0) {
                const int fw = std::max(1, (int)std::lround((r.width - 2) * std::min(fill, 1.0)));
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(c));
                dc.DrawRectangle(r.x + 1, r.y + 1, fw, r.height - 2);
            }
            x += FromDIP(kBar + kGap);
        }
    }

    static void Load(const char* key, Window& w) {
        wxString v;
        if (!wxConfigBase::Get()->Read(key, &v) || v.empty()) {
            return;
        }
        wxArrayString parts = wxSplit(v, '|');
        if (parts.size() != 3) {
            return;
        }
        w.used = std::strtod(parts[0].utf8_str(), nullptr);
        w.status = parts[1].ToStdString();
        w.resetsAt = std::strtoll(parts[2].utf8_str(), nullptr, 10);
        if (w.resetsAt > 0 && w.resetsAt < (long long)std::time(nullptr)) {
            w = Window();
        }
    }

    static void Save(const char* key, const Window& w) {
        wxConfigBase::Get()->Write(key, wxString::Format("%f|%s|%lld", w.used, wxString(w.status), w.resetsAt));
    }

    Window _windows[2];
};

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
    _model = new wxChoice(this, wxID_ANY);
    _model->SetToolTip("Model for your next message. Lighter models use less of your plan's usage. Takes effect on the next message; the conversation carries on.");
    row->Add(_model, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _effort = new wxChoice(this, wxID_ANY);
    for (const char* l : kEffortLabels) {
        _effort->Append(l);
    }
    _effort->SetToolTip("How hard Claude thinks before acting. Lower effort uses less of your plan's usage.");
    row->Add(_effort, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _status = new wxStaticText(this, wxID_ANY, wxEmptyString);
    _status->SetForegroundColour(kStatusGrey);
    row->Add(_status, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
    _images = new wxButton(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    _images->SetToolTip("Pictures pasted with Ctrl+V go with your next message. Click to remove them.");
    _images->Hide();
    row->Add(_images, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(2));
    _indicator = new wxStaticText(this, wxID_ANY, wxEmptyString);
    row->Add(_indicator, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(6));
    _usage = new ClaudeUsageMeter(this);
    row->Add(_usage, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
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
    _input->Bind(wxEVT_CHAR_HOOK, [this, keepKeys](wxKeyEvent& e) {
        const bool paste = ((e.GetKeyCode() == 'V' && (e.ControlDown() || e.CmdDown()) && !e.AltDown()) ||
                            (e.GetKeyCode() == WXK_INSERT && e.ShiftDown()));
        if (paste && PasteImages()) {
            return; // the picture is attached; don't paste anything as text
        }
        keepKeys(e);
    });
    _log->Bind(wxEVT_CHAR_HOOK, keepKeys);
    _input->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { OnSend(); });
    _send->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnSend(); });
    _stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnStop(); });
    _newChat->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnNewChat(); });
    _toggleLog->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnToggleLog(); });
    _model->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const int sel = _model->GetSelection();
        wxString value;
        if (sel >= 0 && sel < (int)std::size(kModels)) {
            value = kModels[sel].value;
        } else if (sel >= 0) {
            value = _model->GetString(sel); // a custom model from the settings
        }
        wxConfigBase::Get()->Write("ClaudeCodeModel", value);
    });
    _effort->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const int sel = _effort->GetSelection();
        wxConfigBase::Get()->Write("ClaudeCodeEffort", wxString(sel > 0 ? kEfforts[sel] : ""));
    });
    LoadModelSettings();
    _images->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        _pendingImages.clear();
        UpdateImageButton();
    });
    _pulse.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        _pulseOn = !_pulseOn;
        UpdateIndicator();
    }, _pulse.GetId());
    UpdateButtons();
}

ClaudeCommandBar::~ClaudeCommandBar() = default;

void ClaudeCommandBar::FocusInput() {
    _input->SetFocus();
}

void ClaudeCommandBar::LoadModelSettings() {
    wxString model;
    wxConfigBase::Get()->Read("ClaudeCodeModel", &model, "");
    _model->Clear();
    int sel = -1;
    for (size_t i = 0; i < std::size(kModels); ++i) {
        _model->Append(kModels[i].label);
        if (model.IsSameAs(kModels[i].value, false)) {
            sel = (int)i;
        }
    }
    if (sel < 0) {
        sel = _model->Append(model); // a full model name typed in the settings
    }
    _model->SetSelection(sel);

    wxString effort;
    wxConfigBase::Get()->Read("ClaudeCodeEffort", &effort, "");
    int esel = 0;
    for (size_t i = 1; i < std::size(kEfforts); ++i) {
        if (effort.IsSameAs(kEfforts[i], false)) {
            esel = (int)i;
        }
    }
    _effort->SetSelection(esel);
    Layout();
}

void ClaudeCommandBar::UpdateButtons() {
    const bool running = _runner->IsRunning();
    _send->Enable(!running);
    _stop->Enable(running);
    _newChat->Enable(!running && !_sessionId.empty());
    if (!running) {
        _status->SetLabel(wxString());
    }
    if (running && !_pulse.IsRunning()) {
        _pulse.Start(500);
    } else if (!running) {
        _pulse.Stop();
        _pulseOn = false;
    }
    UpdateIndicator();
    Layout();
}

void ClaudeCommandBar::UpdateIndicator() {
    const bool running = _runner->IsRunning();
    if (running) {
        _indicator->SetForegroundColour(kWorkingAmber);
        _indicator->SetLabel(wxString(_pulseOn ? L"\u25CB Working" : L"\u25CF Working"));
        _indicator->SetToolTip("Claude is working on your request");
    } else {
        _indicator->SetForegroundColour(kIdleGreen);
        _indicator->SetLabel(wxString(L"\u25CF Idle"));
        _indicator->SetToolTip("Claude is ready for your next request");
    }
    _indicator->Refresh();
}

void ClaudeCommandBar::UpdateImageButton() {
    if (_pendingImages.empty()) {
        _images->Hide();
    } else {
        _images->SetLabel(wxString::Format(L"%d picture%s \u2715", (int)_pendingImages.size(), _pendingImages.size() == 1 ? "" : "s"));
        _images->Show();
    }
    Layout();
}

void ClaudeCommandBar::AddImage(const wxImage& src) {
    if (!src.IsOk()) {
        return;
    }
    if ((int)_pendingImages.size() >= kMaxImages) {
        Append(wxString::Format("Only %d pictures can go with one message.", kMaxImages));
        return;
    }
    wxImage img = src;
    const int longest = std::max(img.GetWidth(), img.GetHeight());
    if (longest > kMaxImageSide) {
        const double scale = (double)kMaxImageSide / longest;
        img.Rescale(std::max(1, (int)(img.GetWidth() * scale)), std::max(1, (int)(img.GetHeight() * scale)), wxIMAGE_QUALITY_HIGH);
    }
    if (wxImage::FindHandler(wxBITMAP_TYPE_PNG) == nullptr) {
        wxImage::AddHandler(new wxPNGHandler());
    }
    wxMemoryOutputStream out;
    if (!img.SaveFile(out, wxBITMAP_TYPE_PNG)) {
        Append("Couldn't attach that picture.");
        return;
    }
    const size_t len = out.GetLength();
    std::vector<char> bytes(len);
    out.CopyTo(bytes.data(), len);
    _pendingImages.push_back(wxBase64Encode(bytes.data(), len).ToStdString());
    UpdateImageButton();
}

bool ClaudeCommandBar::PasteImages() {
    if (!wxTheClipboard->Open()) {
        return false;
    }
    bool used = false;
    if (wxTheClipboard->IsSupported(wxDF_BITMAP)) {
        wxBitmapDataObject data;
        if (wxTheClipboard->GetData(data) && data.GetBitmap().IsOk()) {
            AddImage(data.GetBitmap().ConvertToImage());
            used = true;
        }
    } else if (wxTheClipboard->IsSupported(wxDF_FILENAME)) {
        // Picture files copied in File Explorer.
        wxFileDataObject files;
        if (wxTheClipboard->GetData(files)) {
            for (const auto& f : files.GetFilenames()) {
                const wxString ext = wxFileName(f).GetExt().Lower();
                if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "gif" || ext == "webp") {
                    wxImage img;
                    if (img.LoadFile(f)) {
                        AddImage(img);
                        used = true;
                    }
                }
            }
        }
    }
    wxTheClipboard->Close();
    return used;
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
        "-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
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
    wxString effort;
    wxConfigBase::Get()->Read("ClaudeCodeEffort", &effort, "");
    if (!effort.IsEmpty()) {
        args.push_back("--effort");
        args.push_back(effort.ToStdString());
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
    // One user message on stdin, so pasted pictures can go with the text.
    nlohmann::json content = nlohmann::json::array();
    // A slash command (/init, /compact...) must start the message to be run as one.
    const std::string typed = text.ToStdString(wxConvUTF8);
    content.push_back({ { "type", "text" }, { "text", typed.rfind("/", 0) == 0 ? typed : ContextLine() + typed } });
    for (const auto& b64 : _pendingImages) {
        content.push_back({ { "type", "image" }, { "source", { { "type", "base64" }, { "media_type", "image/png" }, { "data", b64 } } } });
    }
    nlohmann::json msg = { { "type", "user" }, { "message", { { "role", "user" }, { "content", content } } } };
    if (!_pendingImages.empty()) {
        Append(wxString::Format("  (with %d picture%s)", (int)_pendingImages.size(), _pendingImages.size() == 1 ? "" : "s"));
    }
    if (!_runner->Start(args, AutomationSafeDump(msg) + "\n", showDir, cb, error)) {
        Append(wxString::FromUTF8(error));
        UpdateButtons();
        return;
    }
    _sessionShowDir = showDir;
    _pendingImages.clear();
    UpdateImageButton();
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
        const std::string runModel = j.value("model", std::string());
        if (!runModel.empty() && runModel != _lastModel) {
            Append("  (model: " + wxString::FromUTF8(runModel) + ")");
            _lastModel = runModel;
        }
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
    } else if (type == "rate_limit_event" && j.contains("rate_limit_info") && j["rate_limit_info"].is_object()) {
        HandleRateLimit(j["rate_limit_info"]);
    } else if (type == "result") {
        _gotResult = true;
        if (j.value("is_error", false)) {
            Append("Claude stopped with an error: " + wxString::FromUTF8(j.value("result", j.value("subtype", std::string()))));
        }
    }
}

void ClaudeCommandBar::HandleRateLimit(const nlohmann::json& info) {
    auto str = [](const nlohmann::json& o, const char* a, const char* b) {
        for (const char* k : { a, b }) {
            if (o.contains(k) && o[k].is_string()) {
                return o[k].get<std::string>();
            }
        }
        return std::string();
    };
    auto num = [](const nlohmann::json& o, const char* a, const char* b) {
        for (const char* k : { a, b }) {
            if (o.contains(k) && o[k].is_number()) {
                return o[k].get<double>();
            }
        }
        return -1.0;
    };
    auto indexOf = [](const std::string& kind) {
        if (kind == "five_hour") {
            return 0;
        }
        return kind.rfind("seven_day", 0) == 0 ? 1 : -1;
    };
    auto apply = [&](int index, const nlohmann::json& o) {
        if (index >= 0) {
            const double resets = num(o, "resetsAt", "resets_at");
            _usage->Set(index, num(o, "utilization", "utilization"), str(o, "status", "status"), resets > 0 ? (long long)resets : 0);
        }
    };

    // Claude Code lists every plan window under unifiedWindows; the top-level
    // fields describe only the window that is closest to its limit.
    bool sawWeekly = false;
    for (const char* key : { "unifiedWindows", "unified_windows" }) {
        if (info.contains(key) && info[key].is_object()) {
            for (const auto& [kind, w] : info[key].items()) {
                if (!w.is_object()) {
                    continue;
                }
                if (kind == "seven_day") {
                    sawWeekly = true;
                } else if (kind.rfind("seven_day", 0) == 0 && sawWeekly) {
                    continue; // model-specific weekly windows only stand in when there is no overall one
                }
                apply(indexOf(kind), w);
            }
        }
    }
    const std::string kind = str(info, "rateLimitType", "rate_limit_type");
    const std::string status = str(info, "status", "status");
    if (num(info, "utilization", "utilization") >= 0 || status != "allowed") {
        apply(indexOf(kind), info);
    }
    if (status == "rejected") {
        const double resets = num(info, "resetsAt", "resets_at");
        Append("Claude: you've reached your plan's usage limit" +
               (resets > 0 ? wxString(" until ") + wxDateTime((time_t)resets).Format("%a %H:%M") : wxString()) + ".");
    }
}

void ClaudeCommandBar::Finished(int code) {
    if (!_gotResult) {
        if (!_stderr.empty()) {
            Append(wxString::FromUTF8(_stderr));
        }
        if (_stderr.find("login") != std::string::npos || _stderr.find("auth") != std::string::npos) {
            Append("Claude Code isn't signed in on this computer: open a terminal, run claude, and sign in with your Claude account.");
        } else {
            Append(wxString::Format("Claude Code ended without an answer (exit code %d). Your request wasn't carried out; try sending it again.", code));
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
    wxTextEntryDialog modelDlg(this, "Model for Claude to use (haiku, sonnet, opus or a full model name). Leave empty for Claude Code's default. "
                                     "The choice in the Claude bar sets this too.",
                               "Claude Code Settings", model);
    if (modelDlg.ShowModal() == wxID_OK) {
        config->Write("ClaudeCodeModel", modelDlg.GetValue().Trim().Trim(false));
        if (_claudeBar != nullptr) {
            _claudeBar->LoadModelSettings();
        }
    }
}

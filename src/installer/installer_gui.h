// The Linux installer's window (2026-12-17, TheSplitScreenGuy: "an actual application with the same UI as the Windows one"): the
// Windows installer's look (installer.cpp: header, option cards with the accordion arrow, progress bar, log, About,
// buttons) drawn by canvas.h and shown through x11.h. Included by installer_linux.cpp after Install / Uninstall.
// Differences: the window has a fixed size that fits the Deck's 1280 x 800 screen (a little lower than Windows), an
// open card's full text shows in a panel over the others (the window can't grow there), Uninstall / low space / the
// end ask in a panel of their own, and Browse uses KDE's folder picker (kdialog, else zenity).
// --screenshot <file.png> [--shot-open <n>] [--shot-dialog uninstall|space|done] [--shot-busy] draws it to a picture
// (for checks without a screen; also works in the Windows test build).
#pragma once
#include <atomic>
#include <functional>
#include "canvas.h"
#ifndef _WIN32
#include "x11.h"
#endif

namespace gui {
using canvas::Color;
using canvas::Rect;
using canvas::RGB;
constexpr Color kBg = RGB(17, 19, 26), kPanel = RGB(28, 32, 42), kPanelOn = RGB(40, 22, 48), kEdge = RGB(52, 58, 74),
                kPink = RGB(232, 28, 220), kBlue = RGB(102, 204, 255), kText = RGB(236, 238, 244), kMuted = RGB(150, 158, 176),
                kEditBg = RGB(10, 12, 17);
// Layout in 96-dpi units (as installer.cpp), scaled by S(). Lower than Windows so it fits 800 pixels with the task bar.
constexpr int kW = 800, kHeaderH = 100, kPad = 22, kCardW = (kW - 2 * kPad - 12) / 2, kCardH = 58, kCardGap = 8;
constexpr int kFolderY = kHeaderH + 16, kSectionY = kFolderY + 62, kCardsY = kSectionY + 24, kRows = (kOpts + 1) / 2;
constexpr int kBarY = kCardsY + kRows * (kCardH + kCardGap) + 4, kLogY = kBarY + 18, kLogH = 84, kBtnY = kLogY + kLogH + 14, kH = kBtnY + 34 + 18;
enum { idBrowse = 100, idInstall, idUninstall, idClose, idFolder, idDlgYes = 110, idDlgNo, idNone = -1 };
enum Dialog { kNoDialog, kAskUninstall, kAskSpace, kDone, kUpdate };

struct Ui {
    int sc = 1;
    canvas::Canvas cv;
    std::string folder;
    size_t caret = 0;
    bool editing = false, found = false;
    int hover = idNone, pressed = idNone, open = -1;
    Dialog dialog = kNoDialog;
    std::string spaceText;
    int logScroll = 0;   // lines up from the end
    // install / uninstall on a thread of their own
    std::thread worker;
    std::atomic<bool> busy{false}, workDone{false}, workOk{false};
    bool lastWasInstall = false;
    // the folder picker on a thread of its own
    std::thread picker;
    std::atomic<bool> picking{false}, pickDone{false};
    std::string picked;
    bool quit = false;
    // the check for a newer version, then its download, on a thread of their own
    std::thread updater;
    std::atomic<bool> checkDone{false}, loading{false}, loadDone{false};
    std::string newSetup;   // downloaded: started when the window has closed
    int noteScroll = 0, noteMost = 0;

    int S(int v) const { return v * sc; }
    const atlas::Font& F(int which) const {   // 0 body 14, 1 card 15, 2 small 12, 3 section 12 bold, 4 title 40
        static const atlas::Font* one[] = {&atlas::kBody1, &atlas::kCard1, &atlas::kSmall1, &atlas::kSection1, &atlas::kTitle1};
        static const atlas::Font* two[] = {&atlas::kBody2, &atlas::kCard2, &atlas::kSmall2, &atlas::kSection2, &atlas::kTitle2};
        return *(sc == 2 ? two : one)[which];
    }
    int W() const { return S(kW); }
    int H() const { return S(kH); }

    // ---- where things are
    Rect CardRect(int i) const {
        const int col = i % 2, row = i / 2;
        const int x = S(kPad + col * (kCardW + 12)), y = S(kCardsY + row * (kCardH + kCardGap));
        return {x, y, x + S(kCardW), y + S(kCardH)};
    }
    Rect FolderRect() const { return {S(kPad), S(kFolderY + 22), S(kW - kPad - 110), S(kFolderY + 50)}; }
    Rect BtnRect(int id) const {
        if (id == idBrowse) return {S(kW - kPad - 100), S(kFolderY + 21), S(kW - kPad), S(kFolderY + 51)};
        const int k = id == idInstall ? 3 : id == idUninstall ? 2 : 1;
        const int x = S(kW - kPad - k * 120 - (k - 1) * 10);
        return {x, S(kBtnY), x + S(120), S(kBtnY + 34)};
    }
    Rect BarRect() const { return {S(kPad), S(kBarY), S(kW - kPad), S(kBarY + 8)}; }
    Rect LogRect() const { return {S(kPad), S(kLogY), S(kW - kPad), S(kLogY + kLogH)}; }
    Rect DlgRect() const { const int w = S(dialog == kDone || dialog == kUpdate ? 620 : 500), h = S(dialog == kDone ? 310 : dialog == kUpdate ? 470 : 190); return {(W() - w) / 2, (H() - h) / 2, (W() + w) / 2, (H() + h) / 2}; }
    Rect DlgBtn(int id) const {
        const Rect d = DlgRect();
        const int bw = S(dialog == kAskSpace ? 150 : dialog == kUpdate ? 190 : 120);
        if (id == idDlgYes) return {d.r - S(20) - bw, d.b - S(20) - S(34), d.r - S(20), d.b - S(20)};
        return {d.r - S(30) - 2 * bw, d.b - S(20) - S(34), d.r - S(30) - bw, d.b - S(20)};
    }
    bool HasNo() const { return dialog != kDone; }

    std::string FullText(int i) const {
        std::string s = g_opts[i].blurb;
        auto it = g_stat.find(g_opts[i].group);
        if (g_opts[i].group >= 0 && it != g_stat.end() && !it->second.names.empty()) {
            s += "\n";
            for (size_t j = 0; j < it->second.names.size(); j++) s += (j ? ", " : "") + it->second.names[j];
        }
        return s;
    }
    bool Expandable(int i) const {
        auto it = g_stat.find(g_opts[i].group);
        if (g_opts[i].group >= 0 && it != g_stat.end() && !it->second.names.empty()) return true;
        return canvas::Width(F(2), g_opts[i].blurb) > S(kCardW) - S(46) - S(12);
    }
    Rect OverlayRect(int i, std::vector<std::string>* lines = nullptr) const {
        const Rect c = CardRect(i);
        const int w = S(kW - 2 * kPad);
        std::vector<std::string> l = canvas::Wrap(F(2), FullText(i), w - S(46) - S(20));
        const int h = S(31) + int(l.size()) * canvas::LineH(F(2)) + S(14);
        int top = c.b + S(4);
        if (top + h > S(kBtnY) - S(6)) top = std::max(S(kCardsY), c.t - h - S(4));
        if (lines) *lines = l;
        return {S(kPad), top, S(kPad) + w, top + h};
    }
    int Hit(int x, int y) const {
        if (dialog != kNoDialog) {
            if (DlgBtn(idDlgYes).In(x, y)) return idDlgYes;
            if (HasNo() && DlgBtn(idDlgNo).In(x, y)) return idDlgNo;
            return idNone;
        }
        for (int id : {idBrowse, idInstall, idUninstall, idClose}) if (BtnRect(id).In(x, y)) return id;
        if (FolderRect().In(x, y)) return idFolder;
        for (int i = 0; i < kOpts; i++) if (CardRect(i).In(x, y)) return i;
        return idNone;
    }

    // ---- drawing (as installer.cpp's Paint / DrawCard / DrawButton)
    void Header() {
        auto& c = cv;
        const int w = W(), h = S(kHeaderH);
        for (int x = 0; x < w; x++) c.Fill({x, 0, x + 1, h}, canvas::Mix(RGB(14, 34, 70), RGB(96, 8, 92), double(x) / w));
        for (int i = 0; i < 3; i++) {
            const double x0 = w - S(230) + S(i * 46);
            c.Poly({{x0, double(h)}, {x0 + S(26), double(h)}, {x0 + S(86), 0}, {x0 + S(60), 0}}, i == 1 ? kBlue : kPink);
        }
        for (int x = 0; x < w; x++) c.Fill({x, h - S(4), x + 1, h}, canvas::Mix(kBlue, kPink, double(x) / w));
        c.Text(F(4), "MvC2 PARTY EDITION", S(kPad) + S(3), S(8) + S(3), RGB(0, 0, 0));
        c.Text(F(4), "MvC2 PARTY EDITION", S(kPad), S(8), kText);
        int y = S(60);
        for (const std::string& l : canvas::Wrap(F(0), "Setup for MARVEL vs. CAPCOM Fighting Collection: Arcade Classics. The mod, the editor and the rebuilt MvC2 stages are always installed.", w - S(244) - S(kPad))) {
            c.Text(F(0), l, S(kPad) + S(2), y, RGB(214, 206, 230));
            y += canvas::LineH(F(0)) - S(1);
        }
        if (!g_built.empty()) {
            c.Fill({w - S(178), S(7), w - S(8), S(31)}, RGB(20, 16, 40));   // (the text ran over the slashes)
            c.TextIn(F(2), "Version " PARTY_VERSION "  \xC2\xB7  " + g_built, {w - S(300), S(9), w - S(16), S(29)}, kBlue, canvas::Canvas::kRight);
        }
    }
    void Button(int id, const std::string& label, bool primary) {
        const Rect r = BtnRect(id);
        const bool dis = busy && !(id == idClose && loading);
        const bool down = pressed == id && hover == id, hot = hover == id && !dis;
        Color fill = primary ? (down ? RGB(180, 16, 170) : hot ? RGB(244, 70, 234) : kPink) : (down ? kEdge : hot ? RGB(38, 43, 56) : kPanel);
        if (dis) fill = kPanel;
        cv.Box(r, fill, primary && !dis ? fill : hot ? kMuted : kEdge, S(8));
        cv.TextIn(F(1), label, r, dis ? kMuted : kText, canvas::Canvas::kCenter | canvas::Canvas::kVCenter);
    }
    void Card(int i) {
        const Opt& o = g_opts[i];
        const Rect r = CardRect(i);
        const bool on = o.on, dis = busy, hot = hover == i && !dis;
        cv.Box(r, on ? kPanelOn : hot ? RGB(33, 37, 49) : kPanel, on ? kPink : hot ? kMuted : kEdge, S(10), on ? S(2) : 1);
        const Rect box{r.l + S(14), r.t + S(14), r.l + S(34), r.t + S(34)};
        cv.Box(box, on ? kPink : kEditBg, on ? kPink : kEdge, S(5));
        if (on) {
            cv.Line(box.l + S(4), box.t + S(10), box.l + S(8), box.t + S(14), S(3), kText);
            cv.Line(box.l + S(8), box.t + S(14), box.l + S(16), box.t + S(5), S(3), kText);
        }
        if (o.group >= 0) {
            auto it = g_stat.find(o.group);
            const size_t n = it == g_stat.end() ? 0 : it->second.stages.size();
            const uint64_t b = it == g_stat.end() ? 0 : it->second.bytes;
            const std::string meta = o.group == kPalettes ? std::to_string(it == g_stat.end() ? 0 : it->second.files) + " palettes  \xC2\xB7  " + Mb(b)
                                     : o.group == kTracks ? std::to_string(it == g_stat.end() ? 0 : it->second.files) + " songs  \xC2\xB7  " + Mb(b)
                                                          : std::to_string(n) + (n == 1 ? " stage" : " stages") + "  \xC2\xB7  " + Mb(b);
            cv.TextIn(F(2), meta, {r.l + S(46), r.t + S(9), r.r - S(12), r.t + S(29)}, on ? kBlue : kMuted, canvas::Canvas::kRight);
        }
        cv.TextIn(F(1), o.title, {r.l + S(46), r.t + S(7), r.r - S(o.group >= 0 ? 120 : 12), r.t + S(29)}, dis ? kMuted : kText, canvas::Canvas::kEllipsis);
        const bool more = Expandable(i);
        cv.TextIn(F(2), o.blurb, {r.l + S(46), r.t + S(31), r.r - S(more ? 36 : 12), r.b - S(4)}, kMuted, canvas::Canvas::kEllipsis);
        if (more) Arrow(r.r - S(20), r.t + S(39), open == i, on ? kBlue : kMuted);
    }
    void Arrow(int cx, int cy, bool up, Color c) {
        const int k = S(5);
        cv.Line(cx - k, cy + (up ? k / 2 : -k / 2), cx, cy + (up ? -k / 2 : k / 2), S(2), c);
        cv.Line(cx, cy + (up ? -k / 2 : k / 2), cx + k, cy + (up ? k / 2 : -k / 2), S(2), c);
    }
    void Folder() {
        const Rect r = FolderRect();
        cv.Box(r, kEditBg, editing ? kBlue : hover == idFolder ? kMuted : kEdge, S(6));
        const Rect in{r.l + S(8), r.t, r.r - S(8), r.b};
        const auto& f = F(0);
        std::string shown = folder.empty() && !editing ? "Couldn't find the game through Steam: press Browse... or type its folder" : folder;
        const int caretX = canvas::Width(f, folder.substr(0, caret));
        const int shift = editing ? std::max(0, caretX - in.W() + S(4)) : 0;
        if (!editing && !folder.empty() && canvas::Width(f, shown) > in.W()) {   // not typing: the end of a long path, "..." in front
            size_t k = 0;
            while (k < shown.size() && canvas::Width(f, "\xE2\x80\xA6" + shown.substr(k)) > in.W()) k++;
            shown = "\xE2\x80\xA6" + shown.substr(k);
        }
        const Rect old = cv.clip;
        cv.clip = in;
        cv.Text(f, shown, in.l - shift, r.t + (r.H() - canvas::LineH(f)) / 2, folder.empty() ? kMuted : kText);
        if (editing) cv.Fill({in.l - shift + caretX, r.t + S(6), in.l - shift + caretX + std::max(1, S(1)), r.b - S(6)}, kBlue);
        cv.clip = old;
    }
    void Log() {
        const Rect r = LogRect();
        cv.Box(r, kEditBg, kEdge, S(6));
        std::vector<std::string> lines;
        std::vector<int> indent;
        {
            std::lock_guard<std::mutex> l(g_logMutex);
            for (const std::string& s : g_lines) {   // (the log's "  " indents kept)
                size_t sp = 0;
                while (sp < s.size() && s[sp] == ' ') sp++;
                const int in = int(sp) * S(4);
                for (const std::string& w : canvas::Wrap(F(2), s.substr(sp), r.W() - S(16) - in)) { lines.push_back(w); indent.push_back(in); }
            }
        }
        const int lh = canvas::LineH(F(2)), fit = (r.H() - S(10)) / lh;
        const int most = std::max(0, int(lines.size()) - fit);
        logScroll = std::clamp(logScroll, 0, most);
        const int first = most - logScroll;
        const Rect old = cv.clip;
        cv.clip = {r.l + S(2), r.t + S(2), r.r - S(2), r.b - S(2)};
        for (int i = 0; i < fit && first + i < int(lines.size()); i++) cv.Text(F(2), lines[size_t(first + i)], r.l + S(8) + indent[size_t(first + i)], r.t + S(5) + i * lh, kMuted);
        cv.clip = old;
        if (most > 0) {   // a thin scroll mark
            const int th = std::max(S(10), r.H() * fit / int(lines.size()));
            const int ty = r.t + (r.H() - th) * first / most;
            cv.Round({r.r - S(5), ty + S(2), r.r - S(2), ty + th - S(2)}, S(1), kEdge);
        }
    }
    void Overlay() {
        std::vector<std::string> lines;
        const Rect r = OverlayRect(open, &lines);
        cv.Shade({0, 0, W(), H()}, RGB(0, 0, 0), 0.35);
        cv.Box(r, kPanelOn, kBlue, S(10), S(2));
        cv.TextIn(F(1), g_opts[open].title, {r.l + S(46), r.t + S(7), r.r - S(40), r.t + S(29)}, kText, 0);
        Arrow(r.r - S(20), r.t + S(18), true, kBlue);
        int y = r.t + S(31);
        for (const std::string& l : lines) { cv.Text(F(2), l, r.l + S(46), y, kText); y += canvas::LineH(F(2)); }
    }
    void DialogPanel() {
        const Rect d = DlgRect();
        cv.Shade({0, 0, W(), H()}, RGB(0, 0, 0), 0.55);
        cv.Box(d, kPanel, dialog == kDone ? kBlue : kPink, S(12), S(2));
        std::string title, text, yes = "OK", no = "Cancel";
        if (dialog == kAskUninstall) {
            title = "Uninstall";
            text = "Remove the Party Edition mod from this game folder?\nEverything it added goes, including your own stages, skins, music, presets and settings (the party_* folders and party.ini). This can't be undone.";
            yes = "Uninstall";
        } else if (dialog == kAskSpace) {
            title = "Not much space";
            text = spaceText;
            yes = "Install anyway";
        } else if (dialog == kUpdate) {
            title = "Version " + g_up.version + " is out";
            text = "You are running the setup of version " + g_upMine + ". What's new:";
            yes = "Download";
            no = "Not now";
        } else {
            title = "Installed. Two more steps in Steam";
            text = "In Steam, right-click MARVEL vs. CAPCOM Fighting Collection > Properties, then:\n1. Compatibility: tick \"Force the use of a specific Steam Play compatibility tool\" and pick Proton Experimental.\n2. General > Launch Options: enter this (quotes included):";
        }
        cv.Text(F(1), title, d.l + S(20), d.t + S(16), dialog == kDone ? kBlue : kText);
        int y = d.t + S(46);
        for (const std::string& l : canvas::Wrap(F(0), text, d.W() - S(40))) { cv.Text(F(0), l, d.l + S(20), y, kText); y += canvas::LineH(F(0)); }
        if (dialog == kDone) {
            const Rect cmd{d.l + S(20), y + S(8), d.r - S(20), y + S(40)};
            cv.Box(cmd, kEditBg, kEdge, S(6));
            cv.TextIn(F(1), kLaunchOption, cmd, kBlue, canvas::Canvas::kCenter | canvas::Canvas::kVCenter);
            y = cmd.b + S(10);
            for (const std::string& l : canvas::Wrap(F(2), "Then start the game and pick \"Party Edition\" on the Select Game screen. To edit stages and skins on the Deck, use the in-game editor (F11); party_editor.exe is Windows-only.", d.W() - S(40))) {
                cv.Text(F(2), l, d.l + S(20), y, kMuted);
                y += canvas::LineH(F(2));
            }
        }
        if (dialog == kUpdate) {
            const Rect box{d.l + S(20), y + S(6), d.r - S(20), d.b - S(68)};
            cv.Box(box, kEditBg, kEdge, S(6));
            std::vector<std::string> lines;
            size_t i = 0;
            while (i <= g_up.notes.size()) {
                size_t e = g_up.notes.find('\n', i);
                if (e == std::string::npos) e = g_up.notes.size();
                const std::vector<std::string> l = canvas::Wrap(F(0), g_up.notes.substr(i, e - i), box.W() - S(28));
                if (l.empty()) lines.push_back(""); else lines.insert(lines.end(), l.begin(), l.end());
                i = e + 1;
            }
            const int lh = canvas::LineH(F(0)), fit = (box.H() - S(12)) / lh;
            noteMost = std::max(0, int(lines.size()) - fit);
            noteScroll = std::clamp(noteScroll, 0, noteMost);
            for (int k = 0; k < fit && noteScroll + k < int(lines.size()); k++) cv.Text(F(0), lines[size_t(noteScroll + k)], box.l + S(10), box.t + S(6) + k * lh, kText);
            if (noteMost > 0) {
                const int th = std::max(S(16), box.H() * fit / int(lines.size())), ty = box.t + (box.H() - th) * noteScroll / noteMost;
                cv.Round({box.r - S(7), ty + S(3), box.r - S(3), ty + th - S(3)}, S(2), kMuted);
            }
            cv.TextIn(F(2), Mb(g_up.size) + " from GitHub", {d.l + S(20), d.b - S(54), d.l + S(180), d.b - S(20)}, kMuted, canvas::Canvas::kVCenter);
        }
        auto btn = [&](int id, const std::string& label, bool primary) {
            const Rect r = DlgBtn(id);
            const bool down = pressed == id && hover == id, hot = hover == id;
            const Color fill = primary ? (down ? RGB(180, 16, 170) : hot ? RGB(244, 70, 234) : kPink) : (down ? kEdge : hot ? RGB(38, 43, 56) : RGB(22, 25, 34));
            cv.Box(r, fill, primary ? fill : hot ? kMuted : kEdge, S(8));
            cv.TextIn(F(1), label, r, kText, canvas::Canvas::kCenter | canvas::Canvas::kVCenter);
        };
        btn(idDlgYes, yes, true);
        if (HasNo()) btn(idDlgNo, no, false);
    }
    void Paint() {
        cv.Resize(W(), H());
        cv.Fill({0, 0, W(), H()}, kBg);
        Header();
        cv.Text(F(3), "GAME FOLDER", S(kPad), S(kFolderY), kBlue);
        Folder();
        Button(idBrowse, "Browse...", false);
        cv.Text(F(3), "CHOOSE WHAT TO INSTALL", S(kPad), S(kSectionY), kBlue);
        cv.TextIn(F(2), "Stages you already have are kept unless Replace is ticked. Your skins, music and settings are kept.",
                  {S(kPad + 190), S(kSectionY), S(kW - kPad), S(kSectionY + 18)}, kMuted, canvas::Canvas::kRight | canvas::Canvas::kEllipsis);
        for (int i = 0; i < kOpts; i++) Card(i);
        const int prog = g_progress.load();
        if (prog >= 0) {
            const Rect pr = BarRect();
            cv.Box(pr, kPanel, kPanel, S(8));
            Rect fill = pr;
            fill.r = pr.l + int(int64_t(pr.W()) * std::min(prog, 1000) / 1000);
            if (fill.r > fill.l + S(8)) cv.Box(fill, prog >= 1000 ? kBlue : kPink, prog >= 1000 ? kBlue : kPink, S(8));
        }
        Log();
        const int abR = BtnRect(idInstall).l - S(4);   // (up to the Install button, as on Windows)
        cv.TextIn(F(3), "ABOUT", {S(kPad), S(kBtnY - 4), abR, S(kBtnY + 12)}, kBlue, 0);
        cv.TextIn(F(2), "Developed by Claude Code \xC2\xB7 Directed by TheSplitScreenGuy", {S(kPad), S(kBtnY + 12), abR, S(kBtnY + 28)}, kMuted, canvas::Canvas::kEllipsis);
        cv.TextIn(F(2), "Some sprites made with Gemini \xC2\xB7 some music with ACE-Step", {S(kPad), S(kBtnY + 28), abR, S(kBtnY + 44)}, kMuted, canvas::Canvas::kEllipsis);
        Button(idInstall, loading ? "Downloading..." : busy && lastWasInstall ? "Installing..." : "Install", true);
        Button(idUninstall, "Uninstall", false);
        Button(idClose, loading ? "Cancel" : "Close", false);
        if (open >= 0) Overlay();
        if (dialog != kNoDialog) DialogPanel();
    }

    void StartCheck() { updater = std::thread([this] { CheckForUpdate(); checkDone = true; }); }
    void StartDownload() {
        if (busy) return;
        if (updater.joinable()) updater.join();
        busy = loading = true;
        g_cancel = false;
        updater = std::thread([this] { newSetup = DownloadUpdate(); loadDone = true; });
    }
    // ---- what clicks and keys do
    void Run(bool install) {
        if (busy) return;
        if (worker.joinable()) worker.join();
        {
            std::lock_guard<std::mutex> l(g_logMutex);
            g_lines.clear();
        }
        logScroll = 0;
        lastWasInstall = install;
        busy = true;
        workDone = false;
        const std::string game = Trim(folder);
        worker = std::thread([this, install, game] {
            const bool ok = install ? Install(game) : Uninstall(game);
            workOk = ok;
            WriteLogFile();
            workDone = true;
        });
    }
    void StartInstall() {
        const std::string game = Trim(folder);
        if (game.empty()) { ::Log("Press Browse... and pick the game folder (the one with " + std::string(kExeName) + ")."); return; }
        const uint64_t need = WantedBytes();
        const int64_t free = FreeBytes(game);
        if (free >= 0 && uint64_t(free) < need + (300ull << 20)) {
            spaceText = "Only " + Mb(uint64_t(free)) + " is free on that drive; the options you picked need up to about " + Mb(need) +
                        " (less for files you already have). Turn off some stage sets, or free some space first.";
            dialog = kAskSpace;
            return;
        }
        Run(true);
    }
    void Browse() {
        if (picking || busy) return;
        if (picker.joinable()) picker.join();
        picking = true;
        pickDone = false;
        std::string start = Trim(folder);
        if (start.empty() || !IsDir(start)) start = Home();
        picker = std::thread([this, start] {
            std::string q = start;
            std::string esc;
            for (char c : q) { if (c == '\'') esc += "'\\''"; else esc += c; }
            const std::string cmds[] = {
                "kdialog --title 'Pick the MARVEL vs. CAPCOM Fighting Collection folder' --getexistingdirectory '" + esc + "' 2>/dev/null",
                "zenity --file-selection --directory --title='Pick the MARVEL vs. CAPCOM Fighting Collection folder' --filename='" + esc + "/' 2>/dev/null"};
            std::string got;
            bool ran = false;
            for (const std::string& cmd : cmds) {
                const std::string tool = cmd.substr(0, cmd.find(' '));
                if (system(("command -v " + tool + " >/dev/null 2>&1").c_str()) != 0) continue;
                ran = true;
                if (FILE* p = popen(cmd.c_str(), "r")) {
                    char b[4096];
                    while (fgets(b, sizeof(b), p)) got += b;
                    pclose(p);
                }
                break;
            }
            while (!got.empty() && (got.back() == '\n' || got.back() == '\r')) got.pop_back();
            if (!ran) ::Log("No folder picker here (kdialog / zenity): click the folder box and type the folder.");
            picked = got;
            pickDone = true;
        });
    }
    void Activate(int id, int x, int y) {
        if (dialog != kNoDialog) {
            const Dialog d = dialog;
            if (id == idDlgYes) { dialog = kNoDialog; if (d == kAskUninstall) Run(false); else if (d == kAskSpace) Run(true); else if (d == kUpdate) StartDownload(); }
            else if (id == idDlgNo) dialog = kNoDialog;
            return;
        }
        if (id >= 0 && id < kOpts) {
            if (busy) return;
            const Rect r = CardRect(id);
            if (Expandable(id) && x >= r.r - S(40) && y >= r.t + S(24)) { open = open == id ? -1 : id; return; }
            g_opts[id].on = !g_opts[id].on;
            return;
        }
        if (id == idBrowse) Browse();
        else if (id == idInstall && !busy) StartInstall();
        else if (id == idUninstall && !busy) { if (!Trim(folder).empty()) dialog = kAskUninstall; }
        else if (id == idClose && loading) g_cancel = true;
        else if (id == idClose && !busy) quit = true;
    }
    void Press(int x, int y) {
        if (open >= 0 && dialog == kNoDialog) {   // the open card's panel: a click anywhere closes it
            const Rect c = CardRect(open);
            const bool onArrow = c.In(x, y) && x >= c.r - S(40);
            open = -1;
            pressed = idNone;
            if (onArrow) return;
            return;
        }
        pressed = Hit(x, y);
        if (pressed == idFolder && !busy) {
            editing = true;
            const Rect in{FolderRect().l + S(8), 0, 0, 0};
            caret = folder.size();
            const std::vector<uint32_t> cps = canvas::Cps(folder);   // the caret goes where the click was (ASCII paths: byte = character)
            for (size_t i = 0; i <= folder.size(); i++)
                if (in.l + canvas::Width(F(0), folder.substr(0, i)) >= x) { caret = i; break; }
            (void)cps;
        } else if (pressed != idNone) editing = false;
    }
    void Release(int x, int y) {
        const int id = Hit(x, y);
        if (id != idNone && id == pressed && id != idFolder) Activate(id, x, y);
        pressed = idNone;
    }
    void Key(uint32_t sym, bool ctrl) {
        if (dialog != kNoDialog) {
            if (sym == 0xff0d || sym == 0xff8d) Activate(idDlgYes, 0, 0);
            else if (sym == 0xff1b && HasNo()) dialog = kNoDialog;
            else if (sym == 0xff1b) dialog = kNoDialog;
            else if (dialog == kUpdate && (sym == 0xff52 || sym == 0xff54)) noteScroll += sym == 0xff52 ? -1 : 1;
            else if (dialog == kUpdate && (sym == 0xff55 || sym == 0xff56)) noteScroll += sym == 0xff55 ? -10 : 10;
            return;
        }
        if (open >= 0 && sym == 0xff1b) { open = -1; return; }
        if (!editing) return;
        if (sym == 0xff0d || sym == 0xff8d || sym == 0xff1b || sym == 0xff09) { editing = false; return; }
        auto back = [&] { if (caret > 0) { size_t k = caret - 1; while (k > 0 && (uint8_t(folder[k]) & 0xC0) == 0x80) k--; folder.erase(k, caret - k); caret = k; } };
        if (sym == 0xff08) { if (ctrl) { folder.erase(0, caret); caret = 0; } else back(); }
        else if (sym == 0xffff) { if (caret < folder.size()) { size_t k = caret + 1; while (k < folder.size() && (uint8_t(folder[k]) & 0xC0) == 0x80) k++; folder.erase(caret, k - caret); } }
        else if (sym == 0xff51) { while (caret > 0) { caret--; if ((uint8_t(folder[caret]) & 0xC0) != 0x80) break; } }
        else if (sym == 0xff53) { while (caret < folder.size()) { caret++; if (caret == folder.size() || (uint8_t(folder[caret]) & 0xC0) != 0x80) break; } }
        else if (sym == 0xff50) caret = 0;
        else if (sym == 0xff57) caret = folder.size();
        else if (!ctrl && ((sym >= 0x20 && sym < 0x7f) || (sym >= 0xa0 && sym <= 0xff))) {
            std::string u;
            if (sym < 0x80) u = char(sym); else { u += char(0xC0 | sym >> 6); u += char(0x80 | (sym & 0x3F)); }
            folder.insert(caret, u);
            caret += u.size();
        }
    }
    // Called often: picks up the threads' results. true = something changed.
    bool Tick() {
        bool changed = false;
        if (pickDone) {
            pickDone = false;
            picking = false;
            if (picker.joinable()) picker.join();
            if (!picked.empty()) { folder = picked; caret = folder.size(); found = false; if (!Exists(folder + "/" + kExeName)) ::Log("That folder has no " + std::string(kExeName) + "."); }
            changed = true;
        }
        if (checkDone && !busy && dialog == kNoDialog) {
            checkDone = false;
            if (updater.joinable()) updater.join();
            LogUpdate();
            if (g_up.newer) dialog = kUpdate;
            changed = true;
        }
        if (loadDone) {
            loadDone = false;
            if (updater.joinable()) updater.join();
            busy = loading = false;
            if (newSetup.empty()) g_progress = -1; else quit = true;
            changed = true;
        }
        if (workDone) {
            workDone = false;
            if (worker.joinable()) worker.join();
            busy = false;
            if (lastWasInstall && workOk) dialog = kDone;
            changed = true;
        }
        return changed;
    }
    ~Ui() { g_cancel = true; if (updater.joinable()) updater.detach(); if (worker.joinable()) worker.join(); if (picker.joinable()) picker.detach(); }
};

// The window's icon: the header's sweep and slashes in a square.
inline std::vector<uint32_t> Icon(int n) {
    canvas::Canvas c;
    c.Resize(n, n);
    for (int x = 0; x < n; x++) c.Fill({x, 0, x + 1, n}, canvas::Mix(RGB(14, 34, 70), RGB(96, 8, 92), double(x) / n));
    for (int i = 0; i < 3; i++) {
        const double x0 = n * (0.02 + i * 0.30);
        c.Poly({{x0, double(n)}, {x0 + n * 0.17, double(n)}, {x0 + n * 0.47, 0}, {x0 + n * 0.30, 0}}, i == 1 ? kBlue : kPink);
    }
    std::vector<uint32_t> v{uint32_t(n), uint32_t(n)};
    for (Color p : c.px) v.push_back(0xFF000000u | p);
    return v;
}

// --screenshot: the window drawn into a PNG.
inline int Screenshot(const std::string& path, int openCard, const std::string& dlg, bool busyShot, const std::string& folder) {
    Ui u;
    u.sc = g_shotScale == 2 ? 2 : 1;
    u.folder = folder;
    u.caret = folder.size();
    u.open = openCard;
    u.dialog = dlg == "uninstall" ? kAskUninstall : dlg == "space" ? kAskSpace : dlg == "done" ? kDone : dlg == "update" ? kUpdate : kNoDialog;
    if (u.dialog == kUpdate) { CheckForUpdate(); LogUpdate(); }
    u.spaceText = "Only 812 MB is free on that drive; the options you picked need up to about 1180 MB (less for files you already have). Turn off some stage sets, or free some space first.";
    if (busyShot) {
        u.busy = true;
        u.lastWasInstall = true;
        g_progress = 420;
        ::Log("Installing into " + folder + " ...");
        ::Log("  kept your own \"r4-05-club-hotfoot\" (not replaced)");
        ::Log("  rebuilding the Hero Clash versions of the built-in stages from your game's own files ...");
    } else ::Log(folder.empty() ? "Couldn't find the game through Steam: press Browse... and pick its folder." : "Found the game through Steam.");
    u.Paint();
    u.busy = false;
    return u.cv.SavePng(path) ? 0 : 1;
}

#ifndef _WIN32
// Opens the window and runs it. false = no window could be opened (why says why): use the text menu instead.
inline bool Run(std::string& why, const std::string& given) {
    x11::Conn c;
    if (!c.Open(why)) return false;
    Ui u;
    u.sc = c.screenH >= 1500 ? 2 : 1;
    u.folder = !given.empty() && Exists(given + "/" + kExeName) ? given : FindGame();
    u.caret = u.folder.size();
    u.found = !u.folder.empty();
    ::Log(u.found ? "Found the game through Steam." : "Couldn't find the game through Steam: press Browse... and pick its folder.");
    if (g_stat.empty()) ::Log("(No files inside this installer: build it with src\\tools\\makelinuxinstaller.ps1.)");
    c.LoadKeymap();
    const uint32_t win = c.NewId(), gc = c.NewId();
    const int W = u.W(), H = u.H();
    {
        x11::Req r(1, 0);   // CreateWindow (depth and visual: the root's)
        r.U32(win).U32(c.root).U16(uint16_t(std::max(0, (c.screenW - W) / 2))).U16(uint16_t(std::max(0, (c.screenH - H) / 2 - 20)))
            .U16(uint16_t(W)).U16(uint16_t(H)).U16(0).U16(1).U32(0)
            .U32(0x2 | 0x800).U32(kBg).U32(0x1 | 0x4 | 0x8 | 0x20 | 0x40 | 0x8000 | 0x20000);
        c.Send(r);
    }
    {
        x11::Req r(55, 0);   // CreateGC, no GraphicsExpose events
        r.U32(gc).U32(win).U32(0x10000).U32(0);
        c.Send(r);
    }
    const std::string title = "MvC2 Party Edition - Setup";
    c.Prop(win, 39, 31, 8, title.data(), uint32_t(title.size()));                       // WM_NAME
    const uint32_t utf8 = c.Atom("UTF8_STRING"), netName = c.Atom("_NET_WM_NAME");
    if (utf8 && netName) c.Prop(win, netName, utf8, 8, title.data(), uint32_t(title.size()));
    const char cls[] = "mvc2partysetup\0MvC2PartySetup";
    c.Prop(win, 67, 31, 8, cls, sizeof(cls));                                            // WM_CLASS
    const uint32_t protocols = c.Atom("WM_PROTOCOLS"), del = c.Atom("WM_DELETE_WINDOW");
    if (protocols && del) c.Prop(win, protocols, 4, 32, &del, 1);
    uint32_t hints[18] = {16 | 32};                                                     // WM_NORMAL_HINTS: min = max = the size
    hints[5] = hints[7] = uint32_t(W);
    hints[6] = hints[8] = uint32_t(H);
    c.Prop(win, 40, 41, 32, hints, 18);
    if (const uint32_t icon = c.Atom("_NET_WM_ICON")) {
        std::vector<uint32_t> v = Icon(48), v2 = Icon(128);
        v.insert(v.end(), v2.begin(), v2.end());
        c.Prop(win, icon, 6, 32, v.data(), uint32_t(v.size()));
    }
    { x11::Req r(8, 0); r.U32(win); c.Send(r); }                                        // MapWindow
    u.StartCheck();
    bool dirty = true;
    int lastProg = -2;
    size_t lastLines = 0;
    while (!u.quit && !c.dead) {
        c.Poll(dirty ? 0 : 40);
        while (!c.events.empty()) {
            const x11::Packet e = c.events.front();
            c.events.pop_front();
            const int type = e[0] & 0x7F;
            const int ex = int16_t(x11::U16(&e[24])), ey = int16_t(x11::U16(&e[26]));
            if (type == 12) { if (x11::U16(&e[16]) == 0) dirty = true; }                  // Expose
            else if (type == 6) { const int h = u.Hit(ex, ey); if (h != u.hover) { u.hover = h; dirty = true; } }
            else if (type == 8) { if (u.hover != idNone) { u.hover = idNone; dirty = true; } }   // LeaveNotify
            else if (type == 4) {                                                       // ButtonPress
                if (e[1] == 1) u.Press(ex, ey);
                else if (u.dialog == kUpdate && (e[1] == 4 || e[1] == 5)) u.noteScroll += e[1] == 4 ? -3 : 3;
                else if (e[1] == 4 && u.LogRect().In(ex, ey)) u.logScroll++;
                else if (e[1] == 5 && u.LogRect().In(ex, ey)) u.logScroll = std::max(0, u.logScroll - 1);
                dirty = true;
            } else if (type == 5) { if (e[1] == 1) { u.hover = u.Hit(ex, ey); u.Release(ex, ey); } dirty = true; }
            else if (type == 2) { const uint16_t st = x11::U16(&e[28]); u.Key(c.Keysym(e[1], st & 1), (st & 4) != 0); dirty = true; }
            else if (type == 33) { if (del && x11::U32(&e[12]) == del && !u.busy) u.quit = true; }   // the window's close button
            else if (type == 34) c.LoadKeymap();                                         // MappingNotify
        }
        if (u.Tick()) dirty = true;
        const int prog = g_progress.load();
        size_t lines;
        { std::lock_guard<std::mutex> l(g_logMutex); lines = g_lines.size(); }
        if (prog / 4 != lastProg / 4 || lines != lastLines) { lastProg = prog; lastLines = lines; dirty = true; }
        if (dirty) {
            u.Paint();
            c.PutImage(win, gc, u.cv.px.data(), u.cv.w, u.cv.h);
            dirty = false;
        }
    }
    if (!u.newSetup.empty()) StartSetup(u.newSetup, Trim(u.folder), false);
    return true;
}
#endif
}  // namespace gui

// kb_review: a standalone terminal application for reviewing, editing and
// customizing the knowledge base.
//
//   kb_review [--project P] [--stale-days N] [--config FILE]  interactive TUI
//   kb_review report [--json] [--fail-on SEVERITY]            findings as text or JSON
//   kb_review merge KEEP DUPLICATE...                         deprecate duplicates in favour of KEEP
//   kb_review promote ID [--kind K] [--priority N]            raise an entry to guidance
//   kb_review mark ID...                                      record that entries were reviewed
//
// Common options: --project P (review one project and global entries),
// --stale-days N (default 90), --now ISO, --config FILE (JSON settings/macros).
// --fail-on high|medium|low makes report exit 1 when a finding is at least
// that severe (for CI). Connection: QS_KB_HOST, QS_KB_PORT, QS_KB_DB, QS_KB_TOKEN.
// Interactive keys: press ? or M / F10 inside the application.
//
// C++17, standard library and POSIX only (termios, SGR mouse and ANSI escapes).

#include "knowledge_base/Review.h"
#include "knowledge_base/ReviewApp.h"
#include "knowledge_base/ReviewConfig.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

using namespace quanta::kb;

namespace {

constexpr int kDefaultWidth = 80, kDefaultHeight = 24;
constexpr int kKeyWaitMs = 250;
constexpr int kSequenceWaitMs = 30;
constexpr int kEsc = 27, kDel = 127, kCtrlH = 8;
constexpr int kSgrMouseButtonMask = 3;
constexpr int kSgrWheelFlag = 64;
constexpr int kSgrWheelDown = 65;

struct Options {
    std::string command = "interactive";
    std::vector<std::string> args;
    std::string project, now, kind = "guideline", failOn, configPath;
    int staleDays = kDefaultStaleDays, priority = 0;
    bool staleDaysSet = false;
    bool json = false;
};

struct InputEvent {
    enum class Type { None, Key, Mouse };
    Type type = Type::None;
    int key = -1;
    MouseEvent mouse;
};

int usage(const std::string& error = "") {
    if (!error.empty()) std::cerr << "kb_review: " << error << "\n";
    std::cerr << "Usage: kb_review [report|merge KEEP DUP...|promote ID|mark ID...] "
                 "[--project P] [--stale-days N] [--now ISO] [--config FILE] "
                 "[--json] [--fail-on SEVERITY] [--kind K] [--priority N]\n"
                 "Without a command, kb_review opens the interactive TUI (press M or ? for help).\n";
    return 2;
}

Options parse(int argc, char** argv) {
    Options o;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) throw std::invalid_argument("option " + a + " needs a value");
            return argv[++i];
        };
        if (a == "--project") o.project = value();
        else if (a == "--stale-days") {
            o.staleDays = std::stoi(value());
            o.staleDaysSet = true;
        } else if (a == "--now") o.now = value();
        else if (a == "--config") o.configPath = value();
        else if (a == "--kind") o.kind = value();
        else if (a == "--priority") o.priority = std::stoi(value());
        else if (a == "--fail-on") o.failOn = value();
        else if (a == "--json") o.json = true;
        else if (a == "-h" || a == "--help") o.command = "help";
        else if (a.rfind("--", 0) == 0) throw std::invalid_argument("unknown option " + a);
        else positional.push_back(a);
    }
    if (!positional.empty() && o.command != "help") {
        o.command = positional[0];
        o.args.assign(positional.begin() + 1, positional.end());
    }
    if (!o.failOn.empty() && o.failOn != "high" && o.failOn != "medium" && o.failOn != "low") {
        throw std::invalid_argument("--fail-on must be high, medium or low");
    }
    return o;
}

// ----------------------------------------------------------------- terminal
termios g_saved;
bool g_raw = false;
bool g_mouse = false;
volatile sig_atomic_t g_resized = 0;

void writeStr(const char* s) { (void)!::write(STDOUT_FILENO, s, std::strlen(s)); }

void setMouseReporting(bool enabled) {
    if (enabled == g_mouse) return;
    writeStr(enabled ? "\x1b[?1000h\x1b[?1006h" : "\x1b[?1006l\x1b[?1000l");
    g_mouse = enabled;
}

void restoreTerminal() {
    if (!g_raw) return;
    setMouseReporting(false);
    writeStr("\x1b[0m\x1b[?25h\x1b[?1049l");
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved);
    g_raw = false;
}

void onSignal(int sig) {
    restoreTerminal();
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void onResize(int) { g_resized = 1; }

void enterRawMode(bool mouseEnabled) {
    tcgetattr(STDIN_FILENO, &g_saved);
    termios raw = g_saved;
    raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
    raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL));
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    g_raw = true;
    std::atexit(restoreTerminal);
    for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) std::signal(sig, onSignal);
    std::signal(SIGWINCH, onResize);
    writeStr("\x1b[?1049h\x1b[?25l");
    setMouseReporting(mouseEnabled);
}

void terminalSize(int& w, int& h) {
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        w = ws.ws_col;
        h = ws.ws_row;
    } else {
        w = kDefaultWidth;
        h = kDefaultHeight;
    }
}

int readByte(int timeoutMs) {
    pollfd p{STDIN_FILENO, POLLIN, 0};
    if (poll(&p, 1, timeoutMs) <= 0) return -1;
    unsigned char c;
    return ::read(STDIN_FILENO, &c, 1) == 1 ? c : -1;
}

InputEvent decodeSgrMouse() {
    std::string seq;
    int ch = -1;
    while (seq.size() < 24) {
        ch = readByte(kSequenceWaitMs);
        if (ch < 0) return {};
        if (ch == 'M' || ch == 'm') break;
        seq += static_cast<char>(ch);
    }
    if (ch != 'M' && ch != 'm') return {};
    int cb = 0, cx = 1, cy = 1;
    if (std::sscanf(seq.c_str(), "%d;%d;%d", &cb, &cx, &cy) != 3) return {};
    InputEvent ev;
    ev.type = InputEvent::Type::Mouse;
    ev.mouse.col = std::max(0, cx - 1);
    ev.mouse.row = std::max(0, cy - 1);
    ev.mouse.pressed = (ch == 'M');
    if (cb == kSgrWheelFlag) ev.mouse.button = MouseEvent::Button::WheelUp;
    else if (cb == kSgrWheelDown) ev.mouse.button = MouseEvent::Button::WheelDown;
    else {
        const int btn = cb & kSgrMouseButtonMask;
        ev.mouse.button = btn == 0 ? MouseEvent::Button::Left
                          : btn == 1 ? MouseEvent::Button::Middle
                                     : MouseEvent::Button::Right;
    }
    return ev;
}

int decodeCsiNumeric(int firstDigit) {
    std::string num(1, static_cast<char>(firstDigit));
    int ch = -1;
    while (num.size() < 4) {
        ch = readByte(kSequenceWaitMs);
        if (ch < 0 || ch == '~') break;
        num += static_cast<char>(ch);
    }
    if (ch != '~') return keys::kEscape;
    if (num == "1" || num == "7") return keys::kHome;
    if (num == "3") return keys::kDelete;
    if (num == "4" || num == "8") return keys::kEnd;
    if (num == "5") return keys::kPageUp;
    if (num == "6") return keys::kPageDown;
    if (num == "12") return keys::kF2;
    if (num == "13") return keys::kF3;
    if (num == "14") return keys::kF4;
    if (num == "21") return keys::kF10;
    return keys::kEscape;
}

InputEvent keyEvent(int k) {
    InputEvent ev;
    ev.type = InputEvent::Type::Key;
    ev.key = k;
    return ev;
}

InputEvent readInput() {
    int c = readByte(kKeyWaitMs);
    if (c < 0) return {};
    if (c == '\r' || c == '\n') return keyEvent(keys::kEnter);
    if (c == kDel || c == kCtrlH) return keyEvent(keys::kBackspace);
    if (c == '\t') return keyEvent(keys::kTab);
    if (c != kEsc) return keyEvent(c);
    int c1 = readByte(kSequenceWaitMs);
    if (c1 < 0 || (c1 != '[' && c1 != 'O')) return keyEvent(keys::kEscape);
    int c2 = readByte(kSequenceWaitMs);
    if (c1 == '[' && c2 == '<') return decodeSgrMouse();
    switch (c2) {
        case 'A': return keyEvent(keys::kUp);
        case 'B': return keyEvent(keys::kDown);
        case 'C': return keyEvent(keys::kRight);
        case 'D': return keyEvent(keys::kLeft);
        case 'H': return keyEvent(keys::kHome);
        case 'F': return keyEvent(keys::kEnd);
        case 'Z': return keyEvent(keys::kBackTab);
        case 'Q': return keyEvent(keys::kF2);
        case 'R': return keyEvent(keys::kF3);
        case 'S': return keyEvent(keys::kF4);
        default: break;
    }
    if (c2 >= '0' && c2 <= '9') return keyEvent(decodeCsiNumeric(c2));
    return keyEvent(keys::kEscape);
}

void draw(const ReviewApp& app) {
    int w, h;
    terminalSize(w, h);
    std::string frame = "\x1b[H";
    const std::string& theme = app.config().theme;
    const auto lines = app.render(w, h);
    for (size_t i = 0; i < lines.size(); ++i) {
        frame += themeAnsiCode(theme, lines[i].style) + lines[i].text + "\x1b[0m";
        if (i + 1 < lines.size()) frame += "\r\n";
    }
    (void)!::write(STDOUT_FILENO, frame.data(), frame.size());
}

int interactive(KnowledgeBase& kb, const Options& o) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        std::cerr << "kb_review: the interactive review needs a terminal; use 'kb_review report' instead\n";
        return 2;
    }
    const std::string cfgPath = o.configPath.empty() ? defaultConfigPath() : o.configPath;
    ReviewConfig cfg;
    if (std::filesystem::exists(cfgPath)) {
        try {
            cfg = loadReviewConfig(cfgPath);
        } catch (const std::exception& e) {
            std::cerr << "kb_review: warning: " << e.what() << " (using defaults)\n";
        }
    }
    if (o.staleDaysSet) cfg.staleDays = o.staleDays;
    int activeStaleDays = cfg.staleDays;
    auto load = [&kb, o, &activeStaleDays] { return review(kb, o.project, activeStaleDays, o.now); };
    ReviewApp app(&kb, load(), load, cfg, cfgPath);
    enterRawMode(app.config().mouseEnabled);
    draw(app);
    while (true) {
        InputEvent ev = readInput();
        if (g_resized) {
            g_resized = 0;
            draw(app);
        }
        if (ev.type == InputEvent::Type::None) continue;
        activeStaleDays = app.config().staleDays;
        int w, h;
        terminalSize(w, h);
        const bool keep = ev.type == InputEvent::Type::Mouse ? app.handleMouse(ev.mouse, w, h)
                                                             : app.handleKey(ev.key);
        if (!keep) break;
        setMouseReporting(app.config().mouseEnabled);
        draw(app);
    }
    restoreTerminal();
    return 0;
}

int run(const Options& o) {
    if (o.command == "help") return usage();
    KnowledgeBase kb;
    if (o.command == "interactive") return interactive(kb, o);
    if (o.command == "report") {
        ReviewReport r = review(kb, o.project, o.staleDays, o.now);
        if (o.json) std::cout << reviewJson(r).dump() << "\n";
        else std::cout << formatReview(r);
        if (!o.failOn.empty()) {
            const std::map<std::string, int> rank = {{"high", 0}, {"medium", 1}, {"low", 2}};
            for (const auto& f : r.findings) {
                if (rank.at(f.severity) <= rank.at(o.failOn)) return 1;
            }
        }
        return 0;
    }
    if (o.command == "merge") {
        if (o.args.size() < 2) return usage("merge needs the entry to keep and at least one duplicate");
        mergeEntries(kb, o.args[0], std::vector<std::string>(o.args.begin() + 1, o.args.end()));
        std::cout << "Merged " << (o.args.size() - 1) << " entries into " << o.args[0] << "\n";
        return 0;
    }
    if (o.command == "promote") {
        if (o.args.size() != 1) return usage("promote needs one entry id");
        Entry e = promoteEntry(kb, o.args[0], o.kind, o.priority);
        std::cout << e.id << " is now a " << e.kind << " (priority " << e.priority << ")\n";
        return 0;
    }
    if (o.command == "mark") {
        if (o.args.empty()) return usage("mark needs entry ids");
        markReviewed(kb, o.args, o.now);
        std::cout << "Marked " << o.args.size() << " entries reviewed\n";
        return 0;
    }
    return usage("unknown command " + o.command);
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(parse(argc, argv));
    } catch (const std::exception& e) {
        restoreTerminal();
        std::cerr << "kb_review: " << e.what() << "\n";
        return 1;
    }
}

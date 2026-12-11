// kb_review: a standalone Linux application for reviewing the knowledge base.
//
//   kb_review [--project P] [--stale-days N]          interactive full-screen review (needs a terminal)
//   kb_review report [--json] [--fail-on SEVERITY]    findings and overview as text or JSON
//   kb_review html FILE                               self-contained HTML review page
//   kb_review merge KEEP DUPLICATE...                 deprecate duplicates in favour of KEEP
//   kb_review promote ID [--kind K] [--priority N]    raise an entry to guidance (default guideline)
//   kb_review mark ID...                              record that entries were reviewed
//
// Common options: --project P (review one project and global entries),
// --stale-days N (default 90), --now ISO (review as of that time).
// --fail-on high|medium|low makes report exit 1 when a finding is at least
// that severe (for CI). Connection: QS_KB_HOST, QS_KB_PORT, QS_KB_DB, QS_KB_TOKEN.
// Interactive keys: press ? inside the application.
//
// C++17, standard library and POSIX only (termios and ANSI escape sequences).

#include "knowledge_base/Review.h"
#include "knowledge_base/ReviewApp.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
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

constexpr int kDefaultWidth = 80, kDefaultHeight = 24;  // when the terminal size is unknown
constexpr int kKeyWaitMs = 250;      // redraw after a resize even when no key arrives
constexpr int kSequenceWaitMs = 30;  // the rest of an escape sequence arrives within this
constexpr int kEsc = 27, kDel = 127, kCtrlH = 8;

struct Options {
    std::string command = "interactive";
    std::vector<std::string> args;
    std::string project, now, kind = "guideline", failOn;
    int staleDays = kDefaultStaleDays, priority = 0;
    bool json = false;
};

int usage(const std::string& error = "") {
    if (!error.empty()) std::cerr << "kb_review: " << error << "\n";
    std::cerr << "Usage: kb_review [report|html FILE|merge KEEP DUP...|promote ID|mark ID...] "
                 "[--project P] [--stale-days N] [--now ISO] [--json] [--fail-on SEVERITY] "
                 "[--kind K] [--priority N]\n"
                 "Without a command, kb_review opens the interactive review (press ? for keys).\n";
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
        else if (a == "--stale-days") o.staleDays = std::stoi(value());
        else if (a == "--now") o.now = value();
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
volatile sig_atomic_t g_resized = 0;

void restoreTerminal() {
    if (!g_raw) return;
    const char* leave = "\x1b[0m\x1b[?25h\x1b[?1049l";
    (void)!::write(STDOUT_FILENO, leave, std::strlen(leave));
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved);
    g_raw = false;
}

void onSignal(int sig) {
    restoreTerminal();
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void onResize(int) { g_resized = 1; }

void enterRawMode() {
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
    const char* enter = "\x1b[?1049h\x1b[?25l";
    (void)!::write(STDOUT_FILENO, enter, std::strlen(enter));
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

// Decodes one key, including escape sequences for arrows, paging and Shift-Tab.
int readKey() {
    int c = readByte(kKeyWaitMs);
    if (c < 0) return -1;
    if (c == '\r' || c == '\n') return keys::kEnter;
    if (c == kDel || c == kCtrlH) return keys::kBackspace;
    if (c == '\t') return keys::kTab;
    if (c != kEsc) return c;
    int c1 = readByte(kSequenceWaitMs);
    if (c1 < 0) return keys::kEscape;
    if (c1 != '[' && c1 != 'O') return keys::kEscape;
    int c2 = readByte(kSequenceWaitMs);
    switch (c2) {
        case 'A': return keys::kUp;
        case 'B': return keys::kDown;
        case 'H': return keys::kHome;
        case 'F': return keys::kEnd;
        case 'Z': return keys::kBackTab;
        default: break;
    }
    if (c2 >= '0' && c2 <= '9') {
        int c3 = readByte(kSequenceWaitMs);
        if (c3 == '~') {
            if (c2 == '5') return keys::kPageUp;
            if (c2 == '6') return keys::kPageDown;
            if (c2 == '1' || c2 == '7') return keys::kHome;
            if (c2 == '4' || c2 == '8') return keys::kEnd;
        }
    }
    return keys::kEscape;
}

const char* styleCode(ScreenLine::Style s) {
    switch (s) {
        case ScreenLine::Style::Title: return "\x1b[1;7m";
        case ScreenLine::Style::Tab: return "\x1b[1m";
        case ScreenLine::Style::Selected: return "\x1b[7m";
        case ScreenLine::Style::Dim: return "\x1b[2m";
        case ScreenLine::Style::High: return "\x1b[31m";
        case ScreenLine::Style::Medium: return "\x1b[33m";
        case ScreenLine::Style::Low: return "\x1b[32m";
        case ScreenLine::Style::Status: return "\x1b[36m";
        default: return "";
    }
}

void draw(const ReviewApp& app) {
    int w, h;
    terminalSize(w, h);
    std::string frame = "\x1b[H";
    const auto lines = app.render(w, h);
    for (size_t i = 0; i < lines.size(); ++i) {
        frame += styleCode(lines[i].style) + lines[i].text + "\x1b[0m";
        if (i + 1 < lines.size()) frame += "\r\n";
    }
    (void)!::write(STDOUT_FILENO, frame.data(), frame.size());
}

int interactive(KnowledgeBase& kb, const Options& o) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        std::cerr << "kb_review: the interactive review needs a terminal; use 'kb_review report' or "
                     "'kb_review html FILE' instead\n";
        return 2;
    }
    auto load = [&kb, o] { return review(kb, o.project, o.staleDays, o.now); };
    ReviewApp app(&kb, load(), load);
    enterRawMode();
    draw(app);
    while (true) {
        int key = readKey();
        if (g_resized) {
            g_resized = 0;
            draw(app);
        }
        if (key < 0) continue;
        if (!app.handleKey(key)) break;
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
    if (o.command == "html") {
        if (o.args.size() != 1) return usage("html needs one output file");
        std::ofstream out(o.args[0]);
        if (!out) {
            std::cerr << "kb_review: cannot write " << o.args[0] << "\n";
            return 1;
        }
        ReviewReport r = review(kb, o.project, o.staleDays, o.now);
        out << reviewHtml(r);
        std::cout << "Wrote " << o.args[0] << " (" << r.findings.size() << " findings, " << r.entries.size()
                  << " entries, " << r.tasks.size() << " tasks)\n";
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

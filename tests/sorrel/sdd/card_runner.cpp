// card_runner: runs the SDD cards that apply to this environment, checks the
// values they measure against the thresholds in their facts, and reports the
// health of the codebase.
//
//   ./card_runner [environment_facts] [--list] [--json results.json] [--baseline]
//
// Cards are C++ programs in cards/*.cpp, compiled next to their source (make).
// Each card is declared by decorator comments in its source file:
//
//   // @Card: measure_something       starts a card (a file may declare several)
//   // @Situation Default             situation to use (default: Default)
//   // @Facts something.facts         the card's facts file in facts/
//   // @Is python3_available == true  precondition on the facts; all must hold
//   // @Needs g++ == installed        requirement on the facts; all must hold
//   // @Results x_score >= min_score  condition on a measured value; all must hold
//
// Facts files have "Situation: <name>" blocks of "<Is|Needs> <key> = <value>"
// lines. The environment facts (default facts/detected.facts, written by
// detect_facts.sh) say what the environment provides; a card's own facts file
// holds its configuration and thresholds. @Is and @Needs are checked against
// both (the card's facts win).
//
// A card is run with its name as argv[1], the sdd directory as working
// directory and SDD_FACTS_FILE / SDD_SITUATION set. It prints the values it
// measured as "key = value" lines; lines starting with # are details. In
// @Results the operators are == != >= <= > <; the right-hand side is a fact
// name (looked up in the card's facts, then the environment facts) or a
// literal, compared as numbers when both sides are numbers.
//
// Values whose key ends in _score (0-100) are health scores. The run ends with
// a health table (each score, its threshold and its change against
// baseline_<key> from the facts) and the overall health: the mean of the
// scores weighted by each card's "weight" fact (default 1). --baseline writes
// the measured scores back into the facts files as baseline_<key>.
//
// A card passes when it exits 0 and every @Results condition holds. The exit
// status is non-zero if any card failed or is not compiled.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <sys/wait.h>

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

struct Condition {
    std::string key, op, value;
};

// Parses "key <op> value" with op one of == != >= <= > < = ("=" means ==).
bool parse_condition(const std::string& text, Condition& c) {
    static const char* ops[] = {"==", "!=", ">=", "<=", ">", "<", "="};
    size_t best = std::string::npos;
    std::string op;
    for (const char* o : ops) {
        size_t pos = text.find(o);
        if (pos != std::string::npos && (pos < best || (pos == best && std::string(o).size() > op.size()))) {
            best = pos;
            op = o;
        }
    }
    if (best == std::string::npos) return false;
    c.key = trim(text.substr(0, best));
    c.value = trim(text.substr(best + op.size()));
    c.op = op == "=" ? "==" : op;
    return !c.key.empty();
}

bool to_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0';
}

bool compare(const std::string& lhs, const std::string& op, const std::string& rhs) {
    double a, b;
    if (to_number(lhs, a) && to_number(rhs, b)) {
        if (op == "==") return a == b;
        if (op == "!=") return a != b;
        if (op == ">=") return a >= b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        return a < b;
    }
    if (op == "==") return lhs == rhs;
    if (op == "!=") return lhs != rhs;
    return false;  // ordering needs numbers
}

std::string fmt(double v) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << v;
    return out.str();
}

struct Card {
    std::string name;
    fs::path source, executable;
    std::string situation = "Default";
    std::string facts_file;  // relative to facts/, may be empty
    std::vector<Condition> is, needs, results;
};

// facts[situation][key] = value (Is and Needs share one namespace per level)
struct FactSet {
    std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> data;
    bool has_situation(const std::string& s) const { return data.count(s) > 0; }
    const std::map<std::string, std::string>* level(const std::string& s, const std::string& lvl) const {
        auto it = data.find(s);
        if (it == data.end()) return nullptr;
        auto jt = it->second.find(lvl);
        return jt == it->second.end() ? nullptr : &jt->second;
    }
};

FactSet read_facts(const fs::path& path) {
    FactSet facts;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open facts file: " + path.string());
    std::string situation = "Default", line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.rfind("Situation:", 0) == 0) {
            situation = trim(t.substr(10));
            facts.data[situation];
            continue;
        }
        size_t sp = t.find(' '), eq = t.find('=');
        if (sp == std::string::npos || eq == std::string::npos || eq < sp) {
            std::cerr << "warning: " << path.string() << ":" << lineno << ": ignoring malformed fact: " << t << "\n";
            continue;
        }
        facts.data[situation][t.substr(0, sp)][trim(t.substr(sp + 1, eq - sp - 1))] = trim(t.substr(eq + 1));
    }
    return facts;
}

std::vector<Card> discover_cards(const fs::path& cards_dir) {
    std::vector<Card> cards;
    std::vector<fs::path> sources;
    for (const auto& entry : fs::directory_iterator(cards_dir))
        if (entry.is_regular_file() && entry.path().extension() == ".cpp") sources.push_back(entry.path());
    std::sort(sources.begin(), sources.end());
    for (const auto& src : sources) {
        std::ifstream in(src);
        std::string line;
        Card* current = nullptr;
        while (std::getline(in, line)) {
            std::string t = trim(line);
            if (t.rfind("// @", 0) != 0) continue;
            std::string decl = t.substr(4);
            if (decl.rfind("Card:", 0) == 0) {
                Card card;
                card.name = trim(decl.substr(5));
                card.source = src;
                card.executable = src.parent_path() / src.stem();
                cards.push_back(card);
                current = &cards.back();
                continue;
            }
            if (!current) continue;
            size_t sp = decl.find(' ');
            if (sp == std::string::npos) continue;
            std::string kind = decl.substr(0, sp), rest = trim(decl.substr(sp + 1));
            Condition c;
            if (kind == "Situation") {
                current->situation = rest;
            } else if (kind == "Facts") {
                current->facts_file = rest;
            } else if ((kind == "Is" || kind == "Needs" || kind == "Results") && parse_condition(rest, c)) {
                (kind == "Is" ? current->is : kind == "Needs" ? current->needs : current->results).push_back(c);
            } else {
                std::cerr << "warning: " << src.string() << ": card " << current->name
                          << ": ignoring decorator '@" << decl << "'\n";
            }
        }
    }
    return cards;
}

// Looks a fact up in the card's facts, then the environment facts (both levels).
const std::string* lookup(const std::string& key, const std::string& situation,
                          const std::vector<const FactSet*>& sets) {
    for (const FactSet* set : sets) {
        for (const char* lvl : {"Is", "Needs"}) {
            const auto* facts = set->level(situation, lvl);
            if (!facts) continue;
            auto it = facts->find(key);
            if (it != facts->end()) return &it->second;
        }
    }
    return nullptr;
}

std::string unmet(const std::vector<Condition>& conditions, const std::string& situation,
                  const std::vector<const FactSet*>& sets, const std::string& level) {
    for (const auto& c : conditions) {
        const std::string* v = lookup(c.key, situation, sets);
        if (!v) return level + " " + c.key + " is not stated in the facts";
        if (!compare(*v, c.op, c.value)) return level + " " + c.key + " is " + *v + ", needs " + c.op + " " + c.value;
    }
    return "";
}

std::pair<int, std::string> run_command(const std::string& cmd) {
    std::array<char, 256> buffer{};
    std::string output;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) return {-1, ""};
    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) output += buffer.data();
    int status = pclose(pipe);
    int exit_code = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
    return {exit_code, output};
}

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
        else out += static_cast<char>(c);
    }
    return out + "\"";
}

std::string json_value(const std::string& v) {
    double d;
    return to_number(v, d) ? v : json_string(v);
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// Sets "Is <key> = <value>" in a situation block of a facts file, keeping
// every other line (appends to the block when the key is new).
void write_fact(const fs::path& path, const std::string& situation, const std::string& key, const std::string& value) {
    std::ifstream in(path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    in.close();
    std::string current = "Default";
    long block_end = -1;
    bool replaced = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string t = trim(lines[i]);
        if (t.rfind("Situation:", 0) == 0) {
            current = trim(t.substr(10));
            continue;
        }
        if (current != situation) continue;
        if (!t.empty() && t[0] != '#') block_end = static_cast<long>(i);
        size_t sp = t.find(' '), eq = t.find('=');
        if (sp != std::string::npos && eq != std::string::npos && eq > sp &&
            trim(t.substr(sp + 1, eq - sp - 1)) == key) {
            lines[i] = t.substr(0, sp) + " " + key + " = " + value;
            replaced = true;
        }
    }
    if (!replaced) {
        if (block_end < 0) throw std::runtime_error("situation " + situation + " is not in " + path.string());
        lines.insert(lines.begin() + block_end + 1, "Is " + key + " = " + value);
    }
    std::ofstream out(path);
    for (const auto& l : lines) out << l << "\n";
}

struct Score {
    std::string card, key;
    double value, weight;
    std::string threshold, baseline;
};

}  // namespace

int main(int argc, char* argv[]) {
    fs::path sdd_dir = fs::current_path();
    if (sdd_dir.filename() != "sdd") sdd_dir = sdd_dir / "tests/sorrel/sdd";
    fs::path facts_path = sdd_dir / "facts/detected.facts";
    bool list_only = false, baseline = false;
    fs::path json_path;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--list") list_only = true;
        else if (arg == "--baseline") baseline = true;
        else if (arg == "--json" && i + 1 < argc) json_path = fs::absolute(argv[++i]);
        else if (arg == "-h" || arg == "--help") {
            std::cout << "Usage: card_runner [environment_facts] [--list] [--json results.json] [--baseline]\n";
            return 0;
        } else facts_path = fs::absolute(arg);
    }

    FactSet env_facts;
    std::vector<Card> cards;
    try {
        env_facts = read_facts(facts_path);
        cards = discover_cards(sdd_dir / "cards");
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 2;
    }
    fs::current_path(sdd_dir);  // cards use paths relative to the sdd directory

    std::vector<std::string> json_cards;
    std::vector<Score> scores;
    int passed = 0, failed = 0, skipped = 0, not_compiled = 0;
    auto record = [&](const Card& card, const std::string& status, const std::string& detail,
                      const std::map<std::string, std::string>& values) {
        std::string v;
        for (const auto& [k, val] : values) v += (v.empty() ? "" : ", ") + json_string(k) + ": " + json_value(val);
        json_cards.push_back("{\"name\": " + json_string(card.name) + ", \"file\": " +
                             json_string(card.source.filename().string()) + ", \"facts\": " +
                             json_string(card.facts_file) + ", \"status\": " + json_string(status) +
                             ", \"detail\": " + json_string(detail) + ", \"values\": {" + v + "}}");
    };

    for (const auto& card : cards) {
        if (list_only) {
            std::cout << card.name << "  (" << card.source.filename().string() << ", facts "
                      << (card.facts_file.empty() ? "-" : card.facts_file) << ", situation " << card.situation << ")\n";
            continue;
        }
        if (!fs::exists(card.executable)) {
            ++not_compiled;
            std::cout << "NOT COMPILED " << card.name << ": " << card.executable.string()
                      << " does not exist (run make in " << sdd_dir.string() << ")\n";
            record(card, "not-compiled", "no compiled binary", {});
            continue;
        }
        FactSet card_facts;
        const fs::path card_facts_path = sdd_dir / "facts" / card.facts_file;
        if (!card.facts_file.empty()) {
            try {
                card_facts = read_facts(card_facts_path);
            } catch (const std::exception& e) {
                ++failed;
                std::cout << "FAILED " << card.name << ": " << e.what() << "\n";
                record(card, "failed", e.what(), {});
                continue;
            }
        }
        const std::vector<const FactSet*> sets = {&card_facts, &env_facts};
        if (!env_facts.has_situation(card.situation) && !card_facts.has_situation(card.situation)) {
            ++skipped;
            std::cout << "SKIPPED " << card.name << ": situation '" << card.situation << "' is in no facts file\n";
            record(card, "skipped", "situation " + card.situation + " not in the facts", {});
            continue;
        }
        std::string why = unmet(card.is, card.situation, sets, "Is");
        if (why.empty()) why = unmet(card.needs, card.situation, sets, "Needs");
        if (!why.empty()) {
            ++skipped;
            std::cout << "SKIPPED " << card.name << ": " << why << "\n";
            record(card, "skipped", why, {});
            continue;
        }

        std::cout << "Executing Card: " << card.name << std::endl;
        std::string env = "SDD_SITUATION=" + shell_quote(card.situation) + " ";
        if (!card.facts_file.empty()) env += "SDD_FACTS_FILE=" + shell_quote(card_facts_path.string()) + " ";
        auto [exit_code, output] = run_command(env + shell_quote(card.executable.string()) + " " +
                                               shell_quote(card.name) + " 2>&1");
        std::map<std::string, std::string> reported;
        std::istringstream lines(output);
        std::string line;
        while (std::getline(lines, line)) {
            std::cout << "  | " << line << "\n";
            Condition c;
            if (!line.empty() && line[0] != '#' && line.find(" = ") != std::string::npos && parse_condition(line, c))
                reported[c.key] = c.value;
        }
        std::vector<std::string> problems;
        if (exit_code != 0) problems.push_back("exited with status " + std::to_string(exit_code));
        std::map<std::string, std::string> thresholds;
        for (const auto& r : card.results) {
            const std::string* fact = lookup(r.value, card.situation, sets);
            const std::string expected = fact ? *fact : r.value;
            const std::string shown = fact ? r.value + " (" + expected + ")" : expected;
            if (r.key.size() > 6 && r.key.compare(r.key.size() - 6, 6, "_score") == 0)
                thresholds[r.key] += (thresholds[r.key].empty() ? "" : ", ") + r.op + " " + expected;
            auto it = reported.find(r.key);
            if (it == reported.end()) problems.push_back("did not report " + r.key);
            else if (!compare(it->second, r.op, expected))
                problems.push_back(r.key + " = " + it->second + ", needs " + r.op + " " + shown);
        }
        if (card.results.empty()) problems.push_back("declares no @Results to verify");

        const double weight = [&] {
            double w;
            const std::string* f = lookup("weight", card.situation, {&card_facts});
            return f && to_number(*f, w) ? w : 1.0;
        }();
        for (const auto& [key, value] : reported) {
            double v;
            if (key.size() <= 6 || key.compare(key.size() - 6, 6, "_score") != 0 || !to_number(value, v)) continue;
            const std::string* b = lookup("baseline_" + key, card.situation, {&card_facts});
            scores.push_back({card.name, key, v, weight, thresholds[key], b ? *b : ""});
            if (baseline && exit_code == 0 && !card.facts_file.empty())
                write_fact(card_facts_path, card.situation, "baseline_" + key, fmt(v));
        }
        if (problems.empty()) {
            ++passed;
            std::cout << "PASSED " << card.name << "\n";
            record(card, "passed", "", reported);
        } else {
            ++failed;
            std::string detail;
            for (const auto& p : problems) detail += (detail.empty() ? "" : "; ") + p;
            std::cout << "FAILED " << card.name << ": " << detail << "\n";
            record(card, "failed", detail, reported);
        }
    }
    if (list_only) return 0;

    double weighted = 0, weights = 0;
    for (const auto& s : scores) {
        weighted += s.value * s.weight;
        weights += s.weight;
    }
    const bool has_health = weights > 0;
    const double health = has_health ? weighted / weights : 0;

    if (!scores.empty()) {
        std::cout << "\n--- SDD Health ---\n";
        for (const auto& s : scores) {
            std::cout << std::left << std::setw(32) << s.key << std::right << std::setw(6) << fmt(s.value);
            if (!s.threshold.empty()) std::cout << "  (needs " << s.threshold << ")";
            double b;
            if (to_number(s.baseline, b)) {
                const double d = s.value - b;
                std::cout << "  baseline " << fmt(b) << " (" << (d >= 0 ? "+" : "") << fmt(d) << ")";
            }
            std::cout << "\n";
        }
        std::cout << "Overall health: " << fmt(health) << " / 100\n";
        if (baseline) std::cout << "Baselines written to the facts files.\n";
    }
    if (!json_path.empty()) {
        std::ofstream out(json_path);
        out << "{\"facts\": " << json_string(facts_path.string()) << ", \"passed\": " << passed
            << ", \"failed\": " << failed << ", \"skipped\": " << skipped << ", \"not_runnable\": " << not_compiled
            << ", \"health\": " << (has_health ? fmt(health) : "null") << ", \"scores\": {";
        for (size_t i = 0; i < scores.size(); ++i)
            out << (i ? ", " : "") << json_string(scores[i].key) << ": " << fmt(scores[i].value);
        out << "}, \"cards\": [";
        for (size_t i = 0; i < json_cards.size(); ++i) out << (i ? ", " : "") << json_cards[i];
        out << "]}\n";
    }
    std::cout << "\n--- SDD Summary ---\n"
              << "Passed: " << passed << "\nFailed: " << failed << "\nSkipped (preconditions not met): " << skipped
              << "\nNot compiled: " << not_compiled << std::endl;
    return (failed == 0 && not_compiled == 0) ? 0 : 1;
}

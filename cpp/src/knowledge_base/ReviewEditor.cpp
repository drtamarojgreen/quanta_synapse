#include "knowledge_base/ReviewEditor.h"
#include "knowledge_base/Review.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>

namespace quanta::kb {

namespace {

constexpr unsigned char kUtf8Mask = 0xC0;
constexpr unsigned char kUtf8Cont = 0x80;
constexpr int kFirstPrintable = 32;
constexpr int kByteLimit = 256;
constexpr int kMinPriority = 1;
constexpr int kMaxPriority = 10;
constexpr size_t kLabelWidth = 11;
constexpr int kHeaderRows = 2;
constexpr int kButtonCancelOffset = 1;
constexpr int kSaveColMin = 2;
constexpr int kSaveColMax = 12;
constexpr int kCancelColMin = 14;
constexpr int kCancelColMax = 26;
constexpr size_t kIdxKind = 0;
constexpr size_t kIdxTitle = 1;
constexpr size_t kIdxScope = 2;
constexpr size_t kIdxPriority = 3;
constexpr size_t kIdxTags = 4;
constexpr size_t kIdxBody = 5;

bool isCont(unsigned char c) { return (c & kUtf8Mask) == kUtf8Cont; }

std::string trimCopy(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> splitList(const std::string& text, char delim) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string part;
    while (std::getline(in, part, delim)) {
        part = trimCopy(part);
        if (!part.empty()) out.push_back(part);
    }
    return out;
}

std::string joinList(const std::vector<std::string>& items, const std::string& sep) {
    std::string out;
    for (const auto& s : items) out += (out.empty() ? "" : sep) + s;
    return out;
}

std::vector<std::string> priorityChoices() {
    std::vector<std::string> out;
    for (int p = kMinPriority; p <= kMaxPriority; ++p) out.push_back(std::to_string(p));
    return out;
}

size_t prevChar(const std::string& s, size_t pos) {
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && isCont(static_cast<unsigned char>(s[pos]))) --pos;
    return pos;
}

size_t nextChar(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    ++pos;
    while (pos < s.size() && isCont(static_cast<unsigned char>(s[pos]))) ++pos;
    return pos;
}

std::string fitPad(const std::string& s, size_t width) {
    std::string flat;
    for (char c : s) flat += (c == '\r' || c == '\t') ? ' ' : c;
    size_t cols = 0;
    std::string out;
    for (size_t i = 0; i < flat.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(flat[i]);
        if (!isCont(c)) {
            if (cols >= width) break;
            ++cols;
        }
        out += flat[i];
    }
    if (cols < width) out.append(width - cols, ' ');
    return out;
}

std::string formatCursorText(const EditorField& f, bool focused) {
    std::string flat = f.value;
    for (char& c : flat) {
        if (c == '\n') c = '|';
    }
    if (!focused) return flat;
    const size_t pos = std::min(f.cursor, flat.size());
    return flat.substr(0, pos) + "_" + flat.substr(pos);
}

}  // namespace

void ReviewEditor::setField(const std::string& label, const std::string& value,
                            std::vector<std::string> choices, bool multiline) {
    EditorField f;
    f.label = label;
    f.value = value;
    f.choices = std::move(choices);
    f.multiline = multiline;
    f.cursor = f.value.size();
    fields_.push_back(std::move(f));
}

void ReviewEditor::openNewEntry(const std::string& defaultScope) {
    close();
    mode_ = Mode::NewEntry;
    heading_ = "New Knowledge Base Entry";
    setField("Kind", "guideline", {"rule", "instruction", "guideline", "suggestion"});
    setField("Title", "");
    setField("Scope", defaultScope.empty() ? std::string(schema::kGlobalScope) : defaultScope);
    setField("Priority", std::to_string(schema::defaultPriority("guideline")), priorityChoices());
    setField("Tags", "");
    setField("Body", "", {}, true);
    focus_ = 1;  // start on Title
}

void ReviewEditor::openEditEntry(const Entry& entry) {
    close();
    mode_ = Mode::EditEntry;
    heading_ = "Edit Entry " + entry.id + " (v" + std::to_string(entry.version) + ")";
    targetId_ = entry.id;
    expectedVersion_ = entry.version;
    setField("Kind", entry.kind, {"rule", "instruction", "guideline", "suggestion"});
    setField("Title", entry.title);
    setField("Scope", entry.scope);
    setField("Priority", std::to_string(std::clamp(entry.priority, kMinPriority, kMaxPriority)), priorityChoices());
    setField("Tags", joinList(entry.tags, ", "));
    setField("Body", entry.body, {}, true);
    focus_ = 1;
}

void ReviewEditor::openAddLesson(const std::string& taskId, const std::string& taskTitle) {
    close();
    mode_ = Mode::AddLesson;
    heading_ = "Add Lesson to Task " + taskId + " (" + taskTitle + ")";
    targetId_ = taskId;
    setField("Lesson", "");
    setField("Promote", "yes", {"yes", "no"});
    focus_ = 0;
}

void ReviewEditor::openNewTask(const std::string& defaultProject) {
    close();
    mode_ = Mode::NewTask;
    heading_ = "Record New Task";
    setField("Project", defaultProject);
    setField("Title", "");
    setField("Summary", "");
    setField("Outcome", "success", {"success", "partial", "failed", "abandoned"});
    setField("Agent", "");
    setField("Lessons", "", {}, true);
    focus_ = defaultProject.empty() ? 0 : 1;
}

void ReviewEditor::close() {
    mode_ = Mode::None;
    heading_.clear();
    targetId_.clear();
    expectedVersion_ = 0;
    fields_.clear();
    focus_ = 0;
    error_.clear();
}

void ReviewEditor::cycleChoice(EditorField& f, int delta) {
    if (f.choices.empty()) return;
    auto it = std::find(f.choices.begin(), f.choices.end(), f.value);
    const int n = static_cast<int>(f.choices.size());
    const int idx = it == f.choices.end() ? 0 : static_cast<int>(it - f.choices.begin());
    const int next = ((idx + delta) % n + n) % n;
    f.value = f.choices[static_cast<size_t>(next)];
    f.cursor = f.value.size();
}

void ReviewEditor::editText(EditorField& f, int key) {
    if (key == keys::kLeft) f.cursor = prevChar(f.value, f.cursor);
    else if (key == keys::kRight) f.cursor = nextChar(f.value, f.cursor);
    else if (key == keys::kHome) f.cursor = 0;
    else if (key == keys::kEnd) f.cursor = f.value.size();
    else if (key == keys::kBackspace && f.cursor > 0) {
        const size_t p = prevChar(f.value, f.cursor);
        f.value.erase(p, f.cursor - p);
        f.cursor = p;
    } else if (key == keys::kDelete && f.cursor < f.value.size()) {
        const size_t n = nextChar(f.value, f.cursor);
        f.value.erase(f.cursor, n - f.cursor);
    } else if (key >= kFirstPrintable && key < kByteLimit) {
        f.value.insert(f.cursor, 1, static_cast<char>(key));
        ++f.cursor;
    }
}

ReviewEditor::Action ReviewEditor::validateAndSignalSave() {
    error_.clear();
    if (mode_ == Mode::NewEntry || mode_ == Mode::EditEntry) {
        if (trimCopy(fields_[1].value).empty()) {
            error_ = "Title is required.";
            focus_ = 1;
            return Action::Continue;
        }
        if (trimCopy(fields_[2].value).empty()) {
            error_ = "Scope is required (use 'global' or a project name).";
            focus_ = 2;
            return Action::Continue;
        }
    } else if (mode_ == Mode::AddLesson) {
        if (trimCopy(fields_[0].value).empty()) {
            error_ = "Lesson text is required.";
            focus_ = 0;
            return Action::Continue;
        }
    } else if (mode_ == Mode::NewTask) {
        if (trimCopy(fields_[0].value).empty() || trimCopy(fields_[1].value).empty() ||
            trimCopy(fields_[2].value).empty()) {
            error_ = "Project, Title and Summary are required.";
            return Action::Continue;
        }
    }
    return Action::Save;
}

ReviewEditor::Action ReviewEditor::handleKey(int key) {
    const int saveIdx = static_cast<int>(fields_.size());
    const int cancelIdx = saveIdx + kButtonCancelOffset;
    const int total = cancelIdx + 1;
    error_.clear();

    if (key == keys::kEscape) return Action::Cancel;
    if (key == keys::kCtrlS) return validateAndSignalSave();
    if (key == keys::kTab || key == keys::kDown) {
        focus_ = (focus_ + 1) % total;
        return Action::Continue;
    }
    if (key == keys::kBackTab || key == keys::kUp) {
        focus_ = (focus_ + total - 1) % total;
        return Action::Continue;
    }
    if (focus_ == saveIdx) {
        if (key == keys::kEnter || key == ' ') return validateAndSignalSave();
        if (key == keys::kRight) focus_ = cancelIdx;
        return Action::Continue;
    }
    if (focus_ == cancelIdx) {
        if (key == keys::kEnter || key == ' ') return Action::Cancel;
        if (key == keys::kLeft) focus_ = saveIdx;
        return Action::Continue;
    }
    EditorField& field = fields_[static_cast<size_t>(focus_)];
    if (!field.choices.empty()) {
        if (key == keys::kLeft) cycleChoice(field, -1);
        else if (key == keys::kRight || key == ' ') cycleChoice(field, 1);
        else if (key == keys::kEnter) focus_ = (focus_ + 1) % total;
        return Action::Continue;
    }
    if (key == keys::kEnter) {
        if (field.multiline) {
            field.value.insert(field.cursor, 1, '\n');
            ++field.cursor;
        } else {
            focus_ = (focus_ + 1) % total;
        }
        return Action::Continue;
    }
    editText(field, key);
    return Action::Continue;
}

ReviewEditor::Action ReviewEditor::handleMouse(const MouseEvent& ev, int bodyStartRow, int width) {
    if (!ev.pressed || ev.button != MouseEvent::Button::Left) return Action::Continue;
    const int relRow = ev.row - bodyStartRow;
    const int firstFieldRow = kHeaderRows;
    const int fieldEndRow = firstFieldRow + static_cast<int>(fields_.size());
    if (relRow >= firstFieldRow && relRow < fieldEndRow) {
        focus_ = relRow - firstFieldRow;
        EditorField& field = fields_[static_cast<size_t>(focus_)];
        if (!field.choices.empty() && ev.col > static_cast<int>(kLabelWidth)) cycleChoice(field, 1);
        return Action::Continue;
    }
    const int buttonRow = fieldEndRow + 1;
    if (relRow == buttonRow && width > 0) {
        if (ev.col >= kSaveColMin && ev.col <= kSaveColMax) {
            focus_ = static_cast<int>(fields_.size());
            return validateAndSignalSave();
        }
        if (ev.col >= kCancelColMin && ev.col <= kCancelColMax) {
            focus_ = static_cast<int>(fields_.size()) + kButtonCancelOffset;
            return Action::Cancel;
        }
    }
    return Action::Continue;
}

std::vector<ScreenLine> ReviewEditor::render(size_t width, int height) const {
    std::vector<ScreenLine> out;
    out.push_back({fitPad(" " + heading_, width), ScreenLine::Style::Accent});
    out.push_back({fitPad(" Tab/Up/Down: move  Left/Right: cursor or cycle  Ctrl+S: save  Esc: cancel", width),
                   ScreenLine::Style::Dim});
    const int saveIdx = static_cast<int>(fields_.size());
    const int cancelIdx = saveIdx + kButtonCancelOffset;
    for (size_t i = 0; i < fields_.size(); ++i) {
        const auto& f = fields_[i];
        const bool focused = static_cast<int>(i) == focus_;
        std::string label = f.label + ":";
        if (label.size() < kLabelWidth) label.append(kLabelWidth - label.size(), ' ');
        const std::string val = !f.choices.empty()
                                    ? "< " + f.value + " >"
                                    : formatCursorText(f, focused);
        const std::string prefix = focused ? "> " : "  ";
        out.push_back({fitPad(prefix + label + " " + val, width),
                       focused ? ScreenLine::Style::Selected : ScreenLine::Style::Normal});
    }
    out.push_back({fitPad("", width), ScreenLine::Style::Normal});
    const std::string saveBtn = focus_ == saveIdx ? "[* Save *]" : "[  Save  ]";
    const std::string cancelBtn = focus_ == cancelIdx ? "[* Cancel *]" : "[  Cancel  ]";
    out.push_back({fitPad("  " + saveBtn + "   " + cancelBtn, width),
                   (focus_ == saveIdx || focus_ == cancelIdx) ? ScreenLine::Style::Accent : ScreenLine::Style::Tab});
    if (!error_.empty()) {
        out.push_back({fitPad(" Error: " + error_, width), ScreenLine::Style::High});
    }
    while (static_cast<int>(out.size()) < height) {
        out.push_back({fitPad("", width), ScreenLine::Style::Normal});
    }
    if (static_cast<int>(out.size()) > height) out.resize(static_cast<size_t>(height));
    return out;
}

std::string ReviewEditor::commit(KnowledgeBase& kb) {
    if (mode_ == Mode::NewEntry) {
        Entry e;
        e.kind = fields_[kIdxKind].value;
        e.title = trimCopy(fields_[kIdxTitle].value);
        e.scope = trimCopy(fields_[kIdxScope].value);
        e.priority = std::stoi(fields_[kIdxPriority].value);
        e.tags = splitList(fields_[kIdxTags].value, ',');
        e.body = fields_[kIdxBody].value;
        e.author = "kb_review";
        const std::string id = kb.addEntry(e);
        close();
        return "Created entry " + id + ".";
    }
    if (mode_ == Mode::EditEntry) {
        const std::string id = targetId_;
        const int version = expectedVersion_;
        const std::string kind = fields_[kIdxKind].value;
        const std::string title = trimCopy(fields_[kIdxTitle].value);
        const std::string scope = trimCopy(fields_[kIdxScope].value);
        const int priority = std::stoi(fields_[kIdxPriority].value);
        const auto tags = splitList(fields_[kIdxTags].value, ',');
        const std::string body = fields_[kIdxBody].value;
        kb.updateEntry(
            id,
            [&](Entry& e) {
                e.kind = kind;
                e.title = title;
                e.scope = scope;
                e.priority = priority;
                e.tags = tags;
                e.body = body;
            },
            version);
        close();
        return "Updated entry " + id + ".";
    }
    if (mode_ == Mode::AddLesson) {
        const std::string id = targetId_;
        const std::string lesson = trimCopy(fields_[kIdxKind].value);
        const bool promote = fields_[kIdxTitle].value == "yes";
        addTaskLesson(kb, id, lesson, promote);
        close();
        return promote ? "Added and promoted lesson on " + id + "." : "Added lesson to " + id + ".";
    }
    if (mode_ == Mode::NewTask) {
        TaskRecord t;
        t.project = trimCopy(fields_[kIdxKind].value);
        t.title = trimCopy(fields_[kIdxTitle].value);
        t.summary = trimCopy(fields_[kIdxScope].value);
        t.outcome = fields_[kIdxPriority].value;
        t.agent = trimCopy(fields_[kIdxTags].value);
        t.lessons = splitList(fields_[kIdxBody].value, '\n');
        const std::string id = kb.recordTask(t, false);
        close();
        return "Recorded task " + id + ".";
    }
    throw std::runtime_error("Editor is not open");
}

}  // namespace quanta::kb

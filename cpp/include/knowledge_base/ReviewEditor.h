#pragma once
// ReviewEditor: interactive multi-field form editor for creating/editing
// knowledge base entries, adding lessons to tasks and recording new tasks.
// Pure C++17 (no terminal I/O); renders ScreenLines for ReviewApp.

#include "knowledge_base/KnowledgeBase.h"
#include "knowledge_base/ReviewConfig.h"

#include <string>
#include <vector>

namespace quanta::kb {

struct EditorField {
    std::string label;
    std::string value;
    std::vector<std::string> choices;  // non-empty -> cycle field (Left/Right/Space)
    bool multiline = false;
    size_t cursor = 0;
};

class ReviewEditor {
public:
    enum class Mode { None, NewEntry, EditEntry, AddLesson, NewTask };
    enum class Action { Continue, Save, Cancel };

    bool active() const { return mode_ != Mode::None; }
    Mode mode() const { return mode_; }
    const std::string& heading() const { return heading_; }
    const std::string& error() const { return error_; }
    int focus() const { return focus_; }
    const std::vector<EditorField>& fields() const { return fields_; }

    void openNewEntry(const std::string& defaultScope = schema::kGlobalScope);
    void openEditEntry(const Entry& entry);
    void openAddLesson(const std::string& taskId, const std::string& taskTitle);
    void openNewTask(const std::string& defaultProject = "");
    void close();

    Action handleKey(int key);
    Action handleMouse(const MouseEvent& ev, int bodyStartRow, int width);
    std::vector<ScreenLine> render(size_t width, int height) const;

    // Validates fields and writes the change to the knowledge base; returns status text.
    std::string commit(KnowledgeBase& kb);

private:
    void setField(const std::string& label, const std::string& value,
                  std::vector<std::string> choices = {}, bool multiline = false);
    void cycleChoice(EditorField& f, int delta);
    void editText(EditorField& f, int key);
    Action validateAndSignalSave();

    Mode mode_ = Mode::None;
    std::string heading_;
    std::string targetId_;
    int expectedVersion_ = 0;
    std::vector<EditorField> fields_;
    int focus_ = 0;  // 0..fields_.size()-1 for fields, fields_.size() Save, +1 Cancel
    std::string error_;
};

}  // namespace quanta::kb

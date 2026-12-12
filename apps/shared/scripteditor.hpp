// The script editor (ScriptEditor / ScriptEditBox, scripteditor.cpp / scripteditbox.cpp in the original;
// re/decomp/scriptide), opened from Tools & Extras > Script Editor (TopMenu "script_ide"). Data/scripteditor.xml
// SCRIPTEDITOR covers the screen: the toolbar (two rows of drop buttons and buttons, ScriptEditor::process_element),
// the status line (status_rect), the SCRIPTEDITBOX (Courier New 14 with the lexer's colours, the breakpoint gutter)
// and the error output window (err_output_win, 120 pixels at the bottom, LISTBOX2 output_list).
//
// What the port has: several loaded files (Loaded Files), File (new, new from template, load, save, save as, close,
// exit), Edit (insert function from the FUNCBROWSER groups of Data/scriptfunctions.xml, insert trigger from
// TEXT_NEW_TRIGGER, undo / redo, cut / copy / paste, select all, go to line, find / find next / replace), View
// (toggle output, show log), Scroll to trigger / script, breakpoints (toggled in the gutter, kept per file) and Compile
// (the BigHugeScript compiler: errors and warnings in the output window, a double click goes to the line). The
// debugger (Run in IDE, Step Into, Debug, Watch Windows, Stop) needs a running game: the buttons are shown disabled.
// Files load from the install (read only) or the user's Scripts folder; saving writes to the Scripts folder.
#pragma once
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "platform.hpp"
#include "ui.hpp"

class ScriptEditor {
public:
	using IfaceRect = ron::IfaceRect;
	bool init(const ron::GameFiles& files, ron::gfx::UiRenderer& ui, std::string* error);
	void draw(int w, int h);  // the whole screen (UI pixels)
	void mouseMoved(int x, int y);
	void mouseDown(int x, int y, int clicks);
	void mouseDragged(int x, int y);
	void mouseUp(int x, int y);
	void scroll(int dy);
	void key(const KeyEvent& e);
	void textInput(const std::string& utf8);
	// Opens a file (absolute or game-relative path); false when it cannot be read.
	bool open(const std::string& path);
	std::function<void()> onExit;
	std::function<void(const char* key)> onSound;               // a soundglobals.xml key
	std::function<std::string(const std::string&)> translate;  // String::lookup (WINTITLE): titles
	std::string userFolder;  // where Save writes (the Scripts folder); Load lists it and the install's scenario folder
	const std::string& status() const { return status_; }
	std::vector<std::string> outputLines() const;

	struct Pos {
		int line = 0, col = 0;  // col: byte offset in the line
		bool operator==(const Pos& o) const { return line == o.line && col == o.col; }
		bool operator!=(const Pos& o) const { return !(*this == o); }
		bool operator<(const Pos& o) const { return line != o.line ? line < o.line : col < o.col; }
	};

private:
	struct File {
		std::string path;     // absolute; empty for a new file
		std::string name;     // what Loaded Files shows
		bool readOnly = false;  // from the install: Save asks for a new name
		std::vector<std::string> lines{std::string()};
		Pos cur, anchor;      // anchor == cur: no selection
		int top = 0, left = 0;  // first visible line, horizontal pixel scroll
		bool modified = false;
		std::set<int> breaks;
		struct Snap {
			std::vector<std::string> lines;
			Pos cur;
		};
		std::vector<Snap> undo, redo;
	};
	struct Item {  // a toolbar control
		std::string name, title;
		IfaceRect r;
		bool drop = false, enabled = true;
		std::vector<std::string> entries;  // ENTRY names ("" = separator)
	};
	struct Out {
		std::string text;
		int line = -1;  // the line to go to (0-based), -1 none
		bool error = false;
	};
	// A modal prompt (load / save as / go to line / find / replace / insert trigger) or a list (load, functions).
	struct Prompt {
		int kind = 0;  // 0 none, 1 text, 2 load list, 3 function browser, 4 confirm
		std::string title, value, value2;
		int field = 0;  // replace: 0 find, 1 replace with
		std::vector<std::string> buttons;
		std::vector<std::pair<std::string, std::string>> list;  // (shown, value)
		int sel = -1, top = 0, group = 0;
		std::function<void(int button)> done;
	};

	const ron::GameFiles* files_ = nullptr;
	ron::gfx::UiRenderer* ui_ = nullptr;
	std::unique_ptr<ron::IfaceLayout> layout_;
	const ron::XmlElement* win_ = nullptr;
	const ron::XmlElement* toolbar_ = nullptr;
	const ron::XmlElement* edit_ = nullptr;
	std::string templNewTrigger_, templNewScenario_;
	std::set<std::string> builtins_;  // lower-case game function names
	struct FuncGroup {
		std::string name;
		std::vector<std::pair<std::string, std::string>> funcs;  // (name, "name(p1, p2)")
	};
	std::vector<FuncGroup> funcGroups_;
	uint32_t colNormal_ = 0xFF000000, colNumbers_ = 0xFF800080, colStrings_ = 0xFF800000, colOperators_ = 0xFF008080,
	         colKeywords_ = 0xFF000080, colComments_ = 0xFF008000, colGame_ = 0xFF805000, colHeading_ = 0xFF4F2929,
	         colBack_ = 0xFFB4B4B4, colBreak_ = 0xFF808080, colError_ = 0xFFC04000;
	int breakWidth_ = 15, breakPad_ = 8, emptyPad_ = 6, fontSize_ = 14;
	std::string fontFile_ = "Data/Fonts/cour.ttf", fontFamily_ = "Courier New";

	std::vector<std::unique_ptr<File>> filesOpen_;
	int curFile_ = -1;
	int untitled_ = 0;
	std::vector<Item> items_;
	IfaceRect toolbarR_, statusR_, editR_, textR_, outR_, outListR_, outCloseR_, exitR_;
	int w_ = 0, h_ = 0;
	bool outputOn_ = false;
	std::vector<Out> out_;
	int outTop_ = 0, outSel_ = -1;
	std::string status_, statusMsg_;
	uint32_t statusColor_ = 0xFF000000;
	double statusStamp_ = 0;
	int hover_ = -1, pressed_ = -1;
	int openDrop_ = -1, dropHover_ = -1;
	std::vector<IfaceRect> dropRects_;
	IfaceRect dropPanel_;
	bool selecting_ = false, suppressText_ = false;
	Prompt prompt_;
	std::vector<IfaceRect> promptButtons_;
	IfaceRect promptList_, promptGroups_, promptField_, promptField2_;
	std::string findText_, replaceText_;
	int lineH_ = 16, charW_ = 8;

	File* cur() { return curFile_ >= 0 && curFile_ < int(filesOpen_.size()) ? filesOpen_[size_t(curFile_)].get() : nullptr; }
	ron::IfacePiece piece(const ron::XmlElement* w, const std::string& name) const;
	void layout(int w, int h);
	void loadTemplates();
	void loadFunctions();
	void setStatus(const std::string& msg, bool error = false);
	void updateStatus();
	std::string title(const std::string& name) const;
	int codeFont();
	// Editing.
	void snapshot(File& f);
	void insertText(const std::string& text);
	void deleteSelection();
	bool hasSelection() const;
	std::string selectedText() const;
	void moveCursor(Pos p, bool extend);
	void ensureVisible();
	int visibleLines() const;
	Pos posAt(int x, int y);
	int textX(const File& f, int line, int col);
	void command(const std::string& name);
	void newFile(bool fromTemplate);
	void closeFile(int i);
	bool saveFile(File& f, const std::string& path);
	void saveAs();
	void loadDialog();
	void functionBrowser();
	void compile();
	bool findNext(bool wrap);
	void replaceAll();
	std::vector<std::pair<std::string, int>> scanHeads(bool triggers) const;
	void goToLine(int line);
	void openPrompt(int kind, const std::string& title, const std::vector<std::string>& buttons, std::function<void(int)> done);
	// Drawing.
	void drawToolbar();
	void drawButton(const Item& it, int i);
	void drawEditBox();
	void drawLine(const File& f, int line, int x, int y, int font);
	void drawOutput();
	void drawDrop();
	void drawPrompt();
	std::vector<std::string> dropEntries(const Item& it) const;
	void dropChoose(const Item& it, int entry);
	void click();
};

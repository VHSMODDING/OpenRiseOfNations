// The script editor: ScriptEditor / ScriptEditBox (re/decomp/scriptide, Data/scripteditor.xml). See scripteditor.hpp.
#include "scripteditor.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "assets/strings.hpp"
#include "assets/xml.hpp"
#include "script/bhs_builtins.hpp"
#include "script/bhs_compiler.hpp"

namespace rg = ron::gfx;
namespace fs = std::filesystem;
using ron::IfacePiece;
using ron::IfaceRect;

namespace {
constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
constexpr int kKeyEscape = 53;
const char* const kKeywords[] = {"break",   "case",     "continue", "default",        "return",          "do",
                                 "else",    "for",      "if",       "switch",         "while",           "static",
                                 "ref",     "struct",   "array",    "Array",          "trigger",         "run_once",
                                 "labels",  "enable_trigger",       "disable_trigger", "int",            "float",
                                 "bool",    "string",   "void",     "true",           "false",           "include",
                                 "scenario", "general_powers"};

// The English titles of the drop menu entries (the original's DropButton shows the ENTRY names' titles).
struct EntryTitle {
	const char* name;
	const char* title;
};
const EntryTitle kEntryTitles[] = {
    {"new", "New"},
    {"new_temp", "New From Template"},
    {"load", "Load..."},
    {"save", "Save"},
    {"save_as", "Save As..."},
    {"close", "Close Script"},
    {"exit", "Exit"},
    {"insert_func", "Insert Function..."},
    {"insert_trigger", "Insert Trigger..."},
    {"undo", "Undo"},
    {"redo", "Redo"},
    {"cut", "Cut"},
    {"copy", "Copy"},
    {"paste", "Paste"},
    {"select_all", "Select All"},
    {"scroll_to_line", "Go To Line..."},
    {"find", "Find..."},
    {"find_next", "Find Next"},
    {"replace", "Replace..."},
    {"toggle_output", "Toggle Output Window"},
    {"show_log", "Show Script Log"},
    {"toggle_break", "Toggle Breakpoint"},
    {"remove_breaks", "Remove All Breakpoints"},
    {"run", "Run"},
    {"step_into", "Step Into"},
    {"step_to_trigger", "Step To Trigger"},
    {"step_to_line", "Run To Line"},
    {"step_over", "Step Over"},
    {"step_out", "Step Out"},
    {"stop", "Stop"},
    {"watch_statics", "Static Vars"},
    {"watch_locals", "Local Vars"},
    {"watch_triggers", "Triggers"},
    {"watch_custom", "Custom Watch"},
    {"watch_returns", "Return Values"},
};

bool isIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || (static_cast<unsigned char>(c) & 0x80); }

std::string lower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

uint32_t colorOf(const ron::XmlElement& e) {
	return 0xFF000000u | uint32_t(e.get_int("red") & 255) << 16 | uint32_t(e.get_int("green") & 255) << 8 | uint32_t(e.get_int("blue") & 255);
}

// UTF-8 aware cursor steps.
int prevChar(const std::string& s, int i) {
	if (i <= 0) return 0;
	i--;
	while (i > 0 && (static_cast<unsigned char>(s[size_t(i)]) & 0xC0) == 0x80) i--;
	return i;
}
int nextChar(const std::string& s, int i) {
	if (i >= int(s.size())) return int(s.size());
	i++;
	while (i < int(s.size()) && (static_cast<unsigned char>(s[size_t(i)]) & 0xC0) == 0x80) i++;
	return i;
}

std::vector<std::string> splitLines(const std::string& text) {
	std::vector<std::string> out(1);
	for (size_t i = 0; i < text.size(); i++) {
		const char c = text[i];
		if (c == '\r') {
			if (i + 1 < text.size() && text[i + 1] == '\n') i++;
			out.emplace_back();
		} else if (c == '\n') out.emplace_back();
		else if (c == '\t') out.back() += "  ";
		else out.back() += c;
	}
	return out;
}

bool modKey(uint32_t m) { return (m & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0; }
}  // namespace

// ---------------------------------------------------------------- set-up

IfacePiece ScriptEditor::piece(const ron::XmlElement* w, const std::string& name) const {
	return w ? ron::iface_find_piece(*w, name) : IfacePiece{};
}

// ScriptEditor::init @a0f8b0: .\data\scripteditor.xml root/scripteditor, the toolbar, the status rect, the edit box
// (ScriptEditBox::init @a081e0 reads its colours, padding and FONT), the output window, the templates.
bool ScriptEditor::init(const ron::GameFiles& files, rg::UiRenderer& ui, std::string* error) {
	files_ = &files, ui_ = &ui;
	try {
		layout_ = std::make_unique<ron::IfaceLayout>(ron::text_as_utf8(files.read_text("Data/scripteditor.xml")));
	} catch (const std::exception& e) {
		if (error) *error = std::string("Data/scripteditor.xml: ") + e.what();
		return false;
	}
	win_ = layout_->find("SCRIPTEDITOR");
	if (!win_) {
		if (error) *error = "Data/scripteditor.xml has no SCRIPTEDITOR";
		return false;
	}
	// Only the SCRIPTEDITOR's own IFACETEXLOADs: the SCRIPTLOG after it maps TEX_WRAPPER_1 to wrapper_pieces_01-M.
	for (const ron::XmlElement& c : win_->children)
		if (ron::iface_tag_is(c, "IFACETEXLOAD")) ui.add_texload(c.get("id"), c.get("file"));
	toolbar_ = ron::iface_child(*win_, "WINDOW", "toolbar");
	edit_ = ron::iface_child(*win_, "SCRIPTEDITBOX", "scriptedit");
	if (edit_) {
		breakWidth_ = edit_->get_int("break_width", 15);
		breakPad_ = edit_->get_int("break_padding", 8);
		emptyPad_ = edit_->get_int("empty_line_padding", 6);
		for (const ron::XmlElement& c : edit_->children) {
			const std::string n = c.get("name");
			if (ron::iface_tag_is(c, "IFACECOLOR")) {
				const uint32_t col = colorOf(c);
				if (n == "normal") colNormal_ = col;
				else if (n == "numbers") colNumbers_ = col;
				else if (n == "strings") colStrings_ = col;
				else if (n == "operators") colOperators_ = col;
				else if (n == "keywords") colKeywords_ = col;
				else if (n == "comments") colComments_ = col;
				else if (n == "game_functions") colGame_ = col;
				else if (n == "script_heading") colHeading_ = col;
				else if (n == "back_color") colBack_ = col;
				else if (n == "break_color") colBreak_ = col;
			} else if (ron::iface_tag_is(c, "FONT")) {
				std::string p = c.get("ttf_path");
				for (char& ch : p)
					if (ch == '\\') ch = '/';
				while (p.find("//") != std::string::npos) p.replace(p.find("//"), 2, "/");
				if (!p.empty()) fontFile_ = p;
				fontFamily_ = c.get("typeface", fontFamily_);
				fontSize_ = c.get_int("size", 14);
			}
		}
	}
	for (const ron::XmlElement& c : win_->children)
		if (ron::iface_tag_is(c, "IFACECOLOR") && c.get("name") == "error") colError_ = colorOf(c);
	loadTemplates();
	loadFunctions();
	for (const ron::bhs::BuiltinFunc& f : ron::bhs::BuiltinRegistry::standard().funcs()) builtins_.insert(lower(f.name8));
	newFile(false);
	setStatus("Ready");
	return true;
}

// TEXT_NEW_TRIGGER / TEXT_NEW_SCENARIO (ScriptEditor::process_element), the placeholders blanked as do_new does.
void ScriptEditor::loadTemplates() {
	for (const ron::XmlElement& c : win_->children) {
		if (c.name == "TEXT_NEW_TRIGGER") templNewTrigger_ = c.get("#text");
		if (c.name == "TEXT_NEW_SCENARIO") templNewScenario_ = c.get("#text");
	}
	if (templNewTrigger_.empty()) templNewTrigger_ = "trigger $TRIGGERNAME0 (/*$CONDITION_COMMENT1*/)  {\n\n  /*$ACTIONS_COMMENT2*/\n}";
	if (templNewScenario_.empty())
		templNewScenario_ = "scenario () {\n\nlabels {\n  //$LABELS_COMMENT0\n}\n\nrun_once {\n  //$RUNONCE_COMMENT1\n}\n\n/*$BODY_COMMENT2*/\n\n}";
}

// TriggerFuncBrowser: Data/scriptfunctions.xml GROUP > FUNC name > PARAM name.
void ScriptEditor::loadFunctions() {
	funcGroups_.clear();
	try {
		const ron::XmlElement doc = ron::parse_xml(ron::text_as_utf8(files_->read_text("Data/scriptfunctions.xml")));
		const ron::XmlElement* root = doc.child("ROOT");
		if (!root) return;
		FuncGroup all;
		all.name = "All Functions";
		for (const ron::XmlElement& g : root->children) {
			if (g.name != "GROUP") continue;
			FuncGroup fg;
			fg.name = g.get("name");
			for (const ron::XmlElement& f : g.children) {
				if (f.name != "FUNC") continue;
				std::string call = f.get("name") + "(";
				bool first = true;
				for (const ron::XmlElement& p : f.children) {
					if (p.name != "PARAM") continue;
					call += (first ? "" : ", ") + p.get("name");
					first = false;
				}
				call += ")";
				fg.funcs.push_back({f.get("name"), call});
				all.funcs.push_back({f.get("name"), call});
			}
			if (!fg.funcs.empty()) funcGroups_.push_back(fg);
		}
		std::sort(all.funcs.begin(), all.funcs.end());
		all.funcs.erase(std::unique(all.funcs.begin(), all.funcs.end()), all.funcs.end());
		funcGroups_.insert(funcGroups_.begin(), all);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "scriptfunctions.xml: %s\n", e.what());
	}
}

std::string ScriptEditor::title(const std::string& name) const {
	for (const EntryTitle& t : kEntryTitles)
		if (name == t.name) {
			const std::string tr = translate ? translate(t.title) : std::string();
			return tr.empty() ? std::string(t.title) : tr;
		}
	return name;
}

int ScriptEditor::codeFont() { return ui_->font_file(fontFile_, fontFamily_, fontSize_); }

void ScriptEditor::click() {
	if (onSound) onSound("TOP_MENU_BUTTON");
}

// ScriptEditor::set_status_msg: a message shown for msg_display_time, then the cursor position (update_status).
void ScriptEditor::setStatus(const std::string& msg, bool error) {
	statusMsg_ = msg;
	statusColor_ = error ? colError_ : colNormal_;
	statusStamp_ = now_seconds();
}

void ScriptEditor::updateStatus() {
	const File* f = const_cast<ScriptEditor*>(this)->cur();
	status_ = f ? strf("%s%s   Line %d, Col %d", f->name.c_str(), f->modified ? " *" : "", f->cur.line + 1, f->cur.col + 1) : std::string();
	if (!statusMsg_.empty() && now_seconds() - statusStamp_ > 6.0) statusMsg_.clear();
}

std::vector<std::string> ScriptEditor::outputLines() const {
	std::vector<std::string> v;
	for (const Out& o : out_) v.push_back(o.text);
	return v;
}

// ---------------------------------------------------------------- layout

void ScriptEditor::layout(int w, int h) {
	w_ = w, h_ = h;
	items_.clear();
	toolbarR_ = statusR_ = editR_ = outR_ = {};
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, w, h)) {
		const std::string n = ron::iface_attr(*l.el, "name");
		if (ron::iface_tag_is(*l.el, "WINDOW") && n == "toolbar") toolbarR_ = l.rect;
		else if (ron::iface_tag_is(*l.el, "IFACERECT") && n == "status_rect") statusR_ = l.rect;
		else if (ron::iface_tag_is(*l.el, "SCRIPTEDITBOX")) editR_ = l.rect;
		else if (ron::iface_tag_is(*l.el, "WINDOW") && n == "err_output_win") outR_ = l.rect;
	}
	if (toolbarR_.w() <= 0) toolbarR_ = {0, w, 0, 165};
	if (editR_.w() <= 0) editR_ = {0, w, toolbarR_.b, h};
	if (outR_.h() <= 0) outR_ = {0, w, h - 120, h};
	if (toolbar_) {
		for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*toolbar_, toolbarR_.w(), toolbarR_.h())) {
			const bool drop = ron::iface_tag_is(*l.el, "DROPBUTTON");
			if (!drop && !ron::iface_tag_is(*l.el, "BUTTON")) continue;
			Item it;
			it.name = ron::iface_attr(*l.el, "name");
			it.title = ron::iface_attr(*l.el, "title");
			if (translate) {
				const std::string t = translate(it.title);
				if (!t.empty()) it.title = t;
			}
			it.r = l.rect.offset(toolbarR_.l, toolbarR_.t);
			it.drop = drop;
			for (const ron::XmlElement& c : l.el->children)
				if (c.name == "ENTRY") it.entries.push_back(c.get("name"));
			static const char* const kDebug[] = {"run", "step_into", "debug", "watch", "stop"};
			for (const char* d : kDebug)
				if (it.name == d) it.enabled = false;
			if (it.name == "exit") exitR_ = it.r;
			items_.push_back(it);
		}
	}
	if (outputOn_) editR_.b = std::min(editR_.b, outR_.t);
	textR_ = {editR_.l + 24, editR_.r - 2, editR_.t + 2, editR_.b - 2};
	if (edit_) {
		IfaceRect r;
		if (ron::iface_find_rect(*edit_, "IFACERECT", "text_rect", editR_.w(), editR_.h(), r)) textR_ = r.offset(editR_.l, editR_.t);
	}
	// The text starts after the gutter (ScriptEditBox::on_redraw: text_rect.l - break_width - break_padding).
	// Line numbers (an addition) between the border and the gutter.
	textR_.l = std::max(textR_.l, editR_.l + 16 + 34 + breakWidth_ + breakPad_);
	outCloseR_ = {outR_.r - 16, outR_.r, outR_.t, outR_.t + 16};
	outListR_ = {outR_.l, outR_.r, outR_.t + 20, outR_.b};
	const int f = codeFont();
	if (const ron::FontMetrics* m = ui_->font_metrics(f)) lineH_ = std::max(10, m->font_height);
	charW_ = std::max(1, ui_->text_width(f, "M"));
}

int ScriptEditor::visibleLines() const { return std::max(1, textR_.h() / std::max(1, lineH_)); }

// ---------------------------------------------------------------- files

void ScriptEditor::newFile(bool fromTemplate) {
	auto f = std::make_unique<File>();
	f->name = strf("untitled%d.bhs", ++untitled_);
	if (fromTemplate) {
		std::string t = templNewScenario_;
		for (const char* p : {"//$LABELS_COMMENT0", "//$RUNONCE_COMMENT1", "/*$BODY_COMMENT2*/"}) {
			const size_t k = t.find(p);
			if (k != std::string::npos) t.replace(k, std::string(p).size(), std::string(p).find("LABELS") != std::string::npos ? "// labels"
			                                                                       : std::string(p).find("RUNONCE") != std::string::npos ? "// run once"
			                                                                                                                             : "// triggers");
		}
		f->lines = splitLines(t);
	}
	filesOpen_.push_back(std::move(f));
	curFile_ = int(filesOpen_.size()) - 1;
}

bool ScriptEditor::open(const std::string& path) {
	std::string abs = path;
	bool ro = false;
	if (!fs::exists(abs)) {
		abs = files_->resolve(path);
		ro = true;
	} else if (files_->root().size() && abs.rfind(files_->root(), 0) == 0) ro = true;
	if (abs.empty()) return false;
	for (size_t i = 0; i < filesOpen_.size(); i++)
		if (filesOpen_[i]->path == abs) {
			curFile_ = int(i);
			return true;
		}
	std::ifstream in(abs, std::ios::binary);
	if (!in) return false;
	std::stringstream ss;
	ss << in.rdbuf();
	auto f = std::make_unique<File>();
	f->path = abs;
	f->readOnly = ro;
	f->name = fs::path(abs).filename().string();
	f->lines = splitLines(ron::text_as_utf8(ss.str()));
	// An unmodified untitled file is replaced (as the original's first load).
	if (const File* c = cur(); c && c->path.empty() && !c->modified && c->lines.size() == 1 && c->lines[0].empty())
		filesOpen_.erase(filesOpen_.begin() + curFile_);
	filesOpen_.push_back(std::move(f));
	curFile_ = int(filesOpen_.size()) - 1;
	setStatus("Loaded " + abs);
	return true;
}

bool ScriptEditor::saveFile(File& f, const std::string& path) {
	std::ofstream o(path, std::ios::binary);
	if (!o) {
		setStatus("Could not write " + path, true);
		return false;
	}
	for (size_t i = 0; i < f.lines.size(); i++) o << f.lines[i] << (i + 1 < f.lines.size() ? "\r\n" : "");
	f.path = path, f.readOnly = false, f.modified = false;
	f.name = fs::path(path).filename().string();
	setStatus("Saved " + path);
	return true;
}

void ScriptEditor::saveAs() {
	File* f = cur();
	if (!f) return;
	openPrompt(1, "Save the script as (in " + userFolder + "):", {"Save", "Cancel"}, [this](int b) {
		File* f2 = cur();
		if (b != 0 || !f2 || prompt_.value.empty()) return;
		std::string n = prompt_.value;
		if (lower(fs::path(n).extension().string()) != ".bhs") n += ".bhs";
		std::error_code ec;
		fs::create_directories(userFolder, ec);
		saveFile(*f2, (fs::path(userFolder) / fs::path(n).filename()).string());
	});
	prompt_.value = f->name;
}

void ScriptEditor::closeFile(int i) {
	if (i < 0 || i >= int(filesOpen_.size())) return;
	auto doClose = [this, i]() {
		filesOpen_.erase(filesOpen_.begin() + i);
		if (filesOpen_.empty()) newFile(false);
		curFile_ = std::clamp(curFile_ >= i ? curFile_ - 1 : curFile_, 0, int(filesOpen_.size()) - 1);
	};
	if (filesOpen_[size_t(i)]->modified) {
		// ScriptEditor::check_modified: save the changes first?
		openPrompt(4, filesOpen_[size_t(i)]->name + " has changed. Close it without saving?", {"Close", "Cancel"}, [doClose](int b) {
			if (b == 0) doClose();
		});
		return;
	}
	doClose();
}

// LoadWin over .\Scenario with the extension bhs (ScriptEditor::select_file), plus the user's Scripts folder.
void ScriptEditor::loadDialog() {
	openPrompt(2, "Load a script", {"Load", "Cancel"}, [this](int b) {
		if (b != 0 || prompt_.sel < 0 || prompt_.sel >= int(prompt_.list.size())) return;
		if (!open(prompt_.list[size_t(prompt_.sel)].second)) setStatus("Could not read " + prompt_.list[size_t(prompt_.sel)].second, true);
	});
	std::error_code ec;
	auto scan = [&](const fs::path& base, const std::string& tag) {
		if (!fs::exists(base, ec)) return;
		std::vector<std::pair<std::string, std::string>> v;
		for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
			if (ec) break;
			if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".bhs") continue;
			v.push_back({tag + fs::relative(it->path(), base, ec).generic_string(), it->path().string()});
		}
		std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return lower(a.first) < lower(b.first); });
		prompt_.list.insert(prompt_.list.end(), v.begin(), v.end());
	};
	scan(userFolder, "[Scripts] ");
	std::string scen = files_->resolve("scenario");
	if (scen.empty()) scen = (fs::path(files_->root()) / "scenario").string();
	scan(scen, "scenario/");
	prompt_.sel = prompt_.list.empty() ? -1 : 0;
}

// TriggerFuncBrowser: the groups, the functions of the chosen one (filtered by the search text); Insert writes the
// call with its parameter names at the cursor.
void ScriptEditor::functionBrowser() {
	openPrompt(3, "Functions Window", {"Insert", "Cancel"}, [this](int b) {
		if (b != 0 || prompt_.sel < 0 || prompt_.sel >= int(prompt_.list.size())) return;
		insertText(prompt_.list[size_t(prompt_.sel)].second);
	});
	prompt_.group = 0;
	prompt_.value.clear();
}

void ScriptEditor::openPrompt(int kind, const std::string& t, const std::vector<std::string>& buttons, std::function<void(int)> done) {
	prompt_ = Prompt{};
	prompt_.kind = kind, prompt_.title = t, prompt_.buttons = buttons, prompt_.done = std::move(done);
	openDrop_ = -1;
}

// ---------------------------------------------------------------- editing

void ScriptEditor::snapshot(File& f) {
	f.undo.push_back({f.lines, f.cur});
	if (f.undo.size() > 200) f.undo.erase(f.undo.begin());
	f.redo.clear();
	f.modified = true;
}

bool ScriptEditor::hasSelection() const {
	const File* f = const_cast<ScriptEditor*>(this)->cur();
	return f && f->cur != f->anchor;
}

std::string ScriptEditor::selectedText() const {
	const File* f = const_cast<ScriptEditor*>(this)->cur();
	if (!f || f->cur == f->anchor) return {};
	Pos a = f->anchor, b = f->cur;
	if (b < a) std::swap(a, b);
	if (a.line == b.line) return f->lines[size_t(a.line)].substr(size_t(a.col), size_t(b.col - a.col));
	std::string s = f->lines[size_t(a.line)].substr(size_t(a.col)) + "\n";
	for (int l = a.line + 1; l < b.line; l++) s += f->lines[size_t(l)] + "\n";
	return s + f->lines[size_t(b.line)].substr(0, size_t(b.col));
}

void ScriptEditor::deleteSelection() {
	File* f = cur();
	if (!f || f->cur == f->anchor) return;
	Pos a = f->anchor, b = f->cur;
	if (b < a) std::swap(a, b);
	const std::string tail = f->lines[size_t(b.line)].substr(size_t(b.col));
	f->lines[size_t(a.line)] = f->lines[size_t(a.line)].substr(0, size_t(a.col)) + tail;
	f->lines.erase(f->lines.begin() + a.line + 1, f->lines.begin() + b.line + 1);
	f->cur = f->anchor = a;
}

// ScriptEditBox::insert_string: the selection replaced by `text` (new lines split it).
void ScriptEditor::insertText(const std::string& text) {
	File* f = cur();
	if (!f) return;
	snapshot(*f);
	deleteSelection();
	const std::vector<std::string> parts = splitLines(text);
	std::string& line = f->lines[size_t(f->cur.line)];
	const std::string tail = line.substr(size_t(f->cur.col));
	line = line.substr(0, size_t(f->cur.col)) + parts[0];
	int l = f->cur.line;
	for (size_t i = 1; i < parts.size(); i++) f->lines.insert(f->lines.begin() + ++l, parts[i]);
	f->cur.line = l;
	f->cur.col = int(f->lines[size_t(l)].size());
	f->lines[size_t(l)] += tail;
	f->anchor = f->cur;
	ensureVisible();
}

void ScriptEditor::moveCursor(Pos p, bool extend) {
	File* f = cur();
	if (!f) return;
	p.line = std::clamp(p.line, 0, int(f->lines.size()) - 1);
	p.col = std::clamp(p.col, 0, int(f->lines[size_t(p.line)].size()));
	f->cur = p;
	if (!extend) f->anchor = p;
	ensureVisible();
}

void ScriptEditor::ensureVisible() {
	File* f = cur();
	if (!f || textR_.w() <= 0) return;  // not laid out yet
	const int n = visibleLines();
	if (f->cur.line < f->top) f->top = f->cur.line;
	if (f->cur.line >= f->top + n) f->top = f->cur.line - n + 1;
	const int x = ui_->text_width(codeFont(), f->lines[size_t(f->cur.line)].substr(0, size_t(f->cur.col)));
	if (x < f->left) f->left = std::max(0, x - charW_ * 8);
	if (x > f->left + textR_.w() - charW_ * 2) f->left = x - textR_.w() + charW_ * 8;
}

int ScriptEditor::textX(const File& f, int line, int col) {
	return textR_.l - f.left + ui_->text_width(codeFont(), f.lines[size_t(line)].substr(0, size_t(col)));
}

// ScriptEditBox::click_line / recalc_cursor_pos: the line under y, the character nearest x.
ScriptEditor::Pos ScriptEditor::posAt(int x, int y) {
	File* f = cur();
	if (!f) return {};
	Pos p;
	p.line = std::clamp(f->top + (y - textR_.t) / std::max(1, lineH_), 0, int(f->lines.size()) - 1);
	const std::string& s = f->lines[size_t(p.line)];
	const int font = codeFont();
	int px = textR_.l - f->left, i = 0;
	while (i < int(s.size())) {
		const int j = nextChar(s, i);
		const int cw = ui_->text_width(font, s.substr(size_t(i), size_t(j - i)));
		if (x < px + cw / 2) break;
		px += cw, i = j;
	}
	p.col = i;
	return p;
}

void ScriptEditor::goToLine(int line) {
	File* f = cur();
	if (!f) return;
	moveCursor({std::clamp(line, 0, int(f->lines.size()) - 1), 0}, false);
	f->top = std::max(0, f->cur.line - visibleLines() / 3);
}

// Scroll to trigger / Scroll to script (fill_scroll_combos @a09140): the `trigger NAME` heads and the script heads
// (a type or `scenario` followed by a name and an opening parenthesis, at the start of a line).
std::vector<std::pair<std::string, int>> ScriptEditor::scanHeads(bool triggers) const {
	std::vector<std::pair<std::string, int>> v;
	const File* f = const_cast<ScriptEditor*>(this)->cur();
	if (!f) return v;
	bool inComment = false;
	for (int l = 0; l < int(f->lines.size()); l++) {
		const std::string& s = f->lines[size_t(l)];
		size_t i = 0;
		if (inComment) {
			const size_t e = s.find("*/");
			if (e == std::string::npos) continue;
			inComment = false, i = e + 2;
		}
		while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
		if (s.compare(i, 2, "/*") == 0 && s.find("*/", i + 2) == std::string::npos) {
			inComment = true;
			continue;
		}
		auto word = [&](size_t& k) {
			while (k < s.size() && std::isspace(static_cast<unsigned char>(s[k]))) k++;
			const size_t b = k;
			while (k < s.size() && isIdent(s[k])) k++;
			return s.substr(b, k - b);
		};
		size_t k = i;
		const std::string w1 = word(k);
		if (triggers) {
			if (w1 == "trigger") {
				const std::string n = word(k);
				if (!n.empty()) v.push_back({n, l});
			}
			continue;
		}
		static const char* const kTypes[] = {"int", "float", "bool", "string", "void", "scenario"};
		bool type = false;
		for (const char* t : kTypes) type = type || w1 == t;
		if (!type) continue;
		size_t k2 = k;
		const std::string n = word(k2);
		while (k2 < s.size() && std::isspace(static_cast<unsigned char>(s[k2]))) k2++;
		if (w1 == "scenario" && (n.empty() || (k2 < s.size() && s[k2] == '{'))) v.push_back({"scenario", l});
		else if (!n.empty() && k2 < s.size() && s[k2] == '(') v.push_back({n, l});
	}
	return v;
}

bool ScriptEditor::findNext(bool wrap) {
	File* f = cur();
	if (!f || findText_.empty()) return false;
	const std::string needle = lower(findText_);
	Pos from = f->cur;
	if (f->cur != f->anchor && f->anchor < f->cur) from = f->cur;
	for (int pass = 0; pass < (wrap ? 2 : 1); pass++) {
		for (int l = pass ? 0 : from.line; l < int(f->lines.size()); l++) {
			const std::string hay = lower(f->lines[size_t(l)]);
			const size_t k = hay.find(needle, (pass == 0 && l == from.line) ? size_t(from.col) : 0);
			if (k != std::string::npos) {
				f->anchor = {l, int(k)};
				f->cur = {l, int(k + needle.size())};
				ensureVisible();
				return true;
			}
		}
	}
	setStatus("\"" + findText_ + "\" not found", true);
	return false;
}

void ScriptEditor::replaceAll() {
	File* f = cur();
	if (!f || findText_.empty()) return;
	snapshot(*f);
	int n = 0;
	const std::string needle = lower(findText_);
	for (std::string& s : f->lines) {
		size_t k = 0;
		while ((k = lower(s).find(needle, k)) != std::string::npos) {
			s.replace(k, findText_.size(), replaceText_);
			k += replaceText_.size(), n++;
		}
	}
	f->cur.col = std::min(f->cur.col, int(f->lines[size_t(f->cur.line)].size()));
	f->anchor = f->cur;
	setStatus(strf("%d replacement(s)", n));
}

// ScriptEditor::do_compile: the BigHugeScript compiler on the current text (the file itself is not touched: the
// compiler reads the buffer through its resolver), errors and warnings into the output window.
void ScriptEditor::compile() {
	File* f = cur();
	if (!f) return;
	std::error_code ec;
	const fs::path tmpDir = fs::temp_directory_path(ec) / "ron-script-editor";
	fs::create_directories(tmpDir, ec);
	const fs::path tmp = tmpDir / (f->name.empty() ? std::string("untitled.bhs") : f->name);
	{
		std::ofstream o(tmp, std::ios::binary);
		for (size_t i = 0; i < f->lines.size(); i++) o << f->lines[i] << "\r\n";  // CRLF, as the game's files
	}
	// The main file goes by its game-relative path when it comes from the install (includes resolve beside it).
	std::string main = f->path.empty() ? tmp.string() : f->path;
	std::string rel;
	if (f->readOnly && !f->path.empty()) {
		std::error_code e2;
		rel = fs::relative(f->path, files_->root(), e2).generic_string();
		if (!e2 && !rel.empty()) main = rel;
	}
	ron::bhs::CompileOptions o;
	o.builtins = &ron::bhs::BuiltinRegistry::standard();
	const std::string mainKey = lower(main), tmpS = tmp.string(), absKey = f->path;
	o.resolve = [this, mainKey, tmpS, absKey](const std::string& p) -> std::string {
		std::string n = p;
		for (char& c : n)
			if (c == '\\') c = '/';
		if (n.rfind("./", 0) == 0) n = n.substr(2);
		if (lower(n) == mainKey || n == absKey) return tmpS;
		std::error_code e;
		if (!n.empty() && fs::path(n).is_absolute() && fs::exists(n, e)) return n;
		return files_->resolve(n);
	};
	out_.clear();
	outTop_ = 0, outSel_ = -1;
	const double t0 = now_seconds();
	ron::bhs::CompileResult r;
	try {
		r = ron::bhs::compile(main, o);
	} catch (const std::exception& e) {
		r.errors.push_back(std::string("internal error: ") + e.what());
	}
	auto add = [&](const std::string& m, bool err) {
		Out line;
		line.text = (err ? "error: " : "warning: ") + m;
		line.error = err;
		// "path(LINE): message": a line of the edited file is clickable.
		const size_t lp = m.find('('), rp = m.find("): ");
		if (lp != std::string::npos && rp != std::string::npos && rp > lp) {
			const std::string file = lower(m.substr(0, lp));
			const int n = std::atoi(m.c_str() + lp + 1);
			std::string fn = file;
			for (char& c : fn)
				if (c == '\\') c = '/';
			if (n > 0 && (fn == mainKey || fn == lower(tmpS) || fs::path(fn).filename() == lower(fs::path(main).filename().string())))
				line.line = n - 1;
		}
		out_.push_back(line);
	};
	for (const std::string& e : r.errors) add(e, true);
	for (const std::string& w : r.warnings) add(w, false);
	const std::string summary = strf("%s: %d error(s), %d warning(s), %d script(s), %d trigger(s) (%.0f ms)", f->name.c_str(), int(r.errors.size()),
	                                 int(r.warnings.size()), r.stats.scripts, r.stats.triggers, (now_seconds() - t0) * 1000.0);
	out_.push_back({summary, -1, false});
	outputOn_ = true;
	setStatus(r.ok && r.errors.empty() ? "Compiled: " + summary : "Compile failed: " + summary, !(r.ok && r.errors.empty()));
	fs::remove(tmp, ec);
	if (!r.errors.empty() && out_.front().line >= 0) goToLine(out_.front().line);
}

// ScriptEditor::handle_command @a0d3a0: a toolbar button or drop entry.
void ScriptEditor::command(const std::string& n) {
	File* f = cur();
	if (n == "exit") {
		bool dirty = false;
		for (const auto& file : filesOpen_) dirty = dirty || file->modified;
		if (dirty) {
			openPrompt(4, "Some scripts have unsaved changes. Leave the editor?", {"Leave", "Cancel"}, [this](int b) {
				if (b == 0 && onExit) onExit();
			});
			return;
		}
		if (onExit) onExit();
	} else if (n == "close") closeFile(curFile_);
	else if (n == "new") newFile(false);
	else if (n == "new_temp") newFile(true);
	else if (n == "load") loadDialog();
	else if (n == "save") {
		if (f && (f->path.empty() || f->readOnly)) saveAs();
		else if (f) saveFile(*f, f->path);
	} else if (n == "save_as") saveAs();
	else if (n == "compile") compile();
	else if (n == "toggle_output" || n == "show_log") outputOn_ = !outputOn_ || n == "show_log";
	else if (n == "insert_func") functionBrowser();
	else if (n == "insert_trigger") {
		openPrompt(1, "Name of the new trigger:", {"Insert", "Cancel"}, [this](int b) {
			if (b != 0 || prompt_.value.empty()) return;
			std::string t = templNewTrigger_;
			auto rep = [&](const std::string& a, const std::string& z) {
				const size_t k = t.find(a);
				if (k != std::string::npos) t.replace(k, a.size(), z);
			};
			rep("$TRIGGERNAME0", prompt_.value);
			rep("/*$CONDITION_COMMENT1*/", "true");
			rep("/*$ACTIONS_COMMENT2*/", "// actions");
			insertText("\n" + t + "\n");
		});
	} else if (!f) return;
	else if (n == "undo") {
		if (f->undo.empty()) return;
		f->redo.push_back({f->lines, f->cur});
		f->lines = f->undo.back().lines, f->cur = f->anchor = f->undo.back().cur;
		f->undo.pop_back();
		f->modified = true;
		moveCursor(f->cur, false);
	} else if (n == "redo") {
		if (f->redo.empty()) return;
		f->undo.push_back({f->lines, f->cur});
		f->lines = f->redo.back().lines, f->cur = f->anchor = f->redo.back().cur;
		f->redo.pop_back();
		f->modified = true;
		moveCursor(f->cur, false);
	} else if (n == "copy" || n == "cut") {
		if (!hasSelection()) return;
		set_clipboard_text(selectedText());
		if (n == "cut") {
			snapshot(*f);
			deleteSelection();
		}
	} else if (n == "paste") {
		const std::string t = clipboard_text();
		if (!t.empty()) insertText(t);
	} else if (n == "select_all") {
		f->anchor = {0, 0};
		f->cur = {int(f->lines.size()) - 1, int(f->lines.back().size())};
	} else if (n == "scroll_to_line") {
		openPrompt(1, "Go to line:", {"Go", "Cancel"}, [this](int b) {
			if (b == 0 && !prompt_.value.empty()) goToLine(std::atoi(prompt_.value.c_str()) - 1);
		});
	} else if (n == "find") {
		openPrompt(1, "Find:", {"Find", "Cancel"}, [this](int b) {
			if (b != 0) return;
			findText_ = prompt_.value;
			findNext(true);
		});
		prompt_.value = hasSelection() ? selectedText() : findText_;
	} else if (n == "find_next") {
		if (findText_.empty()) command("find");
		else findNext(true);
	} else if (n == "replace") {
		openPrompt(1, "Replace (all occurrences, case ignored):", {"Replace All", "Cancel"}, [this](int b) {
			if (b != 0) return;
			findText_ = prompt_.value, replaceText_ = prompt_.value2;
			replaceAll();
		});
		prompt_.value = findText_, prompt_.value2 = replaceText_;
		prompt_.field = 0;
		prompt_.kind = 1;
		prompt_.list = {{"replace", ""}};  // marks the two-field form
	} else if (n == "toggle_break") {
		if (!f->breaks.erase(f->cur.line)) f->breaks.insert(f->cur.line);
	} else if (n == "remove_breaks") f->breaks.clear();
	else if (n == "run" || n == "step_into" || n == "debug" || n == "watch" || n == "stop" || n.rfind("step_", 0) == 0 || n.rfind("watch_", 0) == 0)
		setStatus("The debugger runs scripts inside a game: not available in the editor yet.", true);
}

// ---------------------------------------------------------------- drop menus

std::vector<std::string> ScriptEditor::dropEntries(const Item& it) const {
	std::vector<std::string> v;
	if (it.name == "select_file") {
		for (const auto& f : filesOpen_) v.push_back(f->name + (f->modified ? " *" : ""));
		return v;
	}
	if (it.name == "scroll_to_trigger" || it.name == "scroll_to_script") {
		for (const auto& h : scanHeads(it.name == "scroll_to_trigger")) v.push_back(h.first);
		if (v.empty()) v.push_back("(none)");
		return v;
	}
	for (const std::string& e : it.entries) v.push_back(e.empty() ? std::string() : title(e));
	return v;
}

void ScriptEditor::dropChoose(const Item& it, int entry) {
	if (entry < 0) return;
	if (it.name == "select_file") {
		if (entry < int(filesOpen_.size())) curFile_ = entry;
		return;
	}
	if (it.name == "scroll_to_trigger" || it.name == "scroll_to_script") {
		const auto heads = scanHeads(it.name == "scroll_to_trigger");
		if (entry < int(heads.size())) goToLine(heads[size_t(entry)].second);
		return;
	}
	if (entry < int(it.entries.size()) && !it.entries[size_t(entry)].empty()) command(it.entries[size_t(entry)]);
}

// ---------------------------------------------------------------- drawing

void ScriptEditor::draw(int w, int h) {
	layout(w, h);
	updateStatus();
	rg::UiRenderer& ui = *ui_;
	ui.next_window();
	drawEditBox();
	if (outputOn_) drawOutput();
	drawToolbar();
	if (openDrop_ >= 0) drawDrop();
	if (prompt_.kind) drawPrompt();
}

// The toolbar (on_window_redraw): its back tile and misc border, the buttons (on_button_redraw), the status line
// (status_rect, colour-blend 0x647f7f7f, font 14 black: the message, else the file and cursor position).
void ScriptEditor::drawToolbar() {
	rg::UiRenderer& ui = *ui_;
	ui.next_window();
	const IfacePiece back = piece(toolbar_, "back");
	if (back.valid()) ui.tile(back, toolbarR_);
	else ui.fill(float(toolbarR_.l), float(toolbarR_.t), float(toolbarR_.w()), float(toolbarR_.h()), 0xFF404040);
	ui.next_layer();
	if (toolbar_) ui.border(ron::iface_find_border(*toolbar_, "misc"), toolbarR_);
	ui.next_layer();
	for (size_t i = 0; i < items_.size(); i++) drawButton(items_[i], int(i));
	ui.next_layer();
	ui.fill(float(statusR_.l), float(statusR_.t), float(statusR_.w()), float(statusR_.h()), 0x647f7f7f, rg::UiType::ColorBlend);
	ui.next_layer();
	const int f14 = ui.font(14, -1);
	const ron::FontMetrics* m = ui.font_metrics(f14);
	const int fh = m ? m->font_height : 16;
	ui.text(f14, status_, float(statusR_.l + 4), float(statusR_.t + 2), kBlack);
	if (!statusMsg_.empty()) ui.text(f14, statusMsg_, float(statusR_.l + 4), float(statusR_.t + 2 + fh), statusColor_);
}

// ScriptEditor::on_button_redraw @a0bc90: small_button_left / mid / right drawn as an expander, the row picked by the
// state (0 highlighted, 1 normal, 2 pressed or disabled: (height + 1) * state down), the title in font 12 white
// (2 pixels down and right when pressed or disabled), the drop arrow 6 pixels from the right of a drop button.
void ScriptEditor::drawButton(const Item& it, int i) {
	rg::UiRenderer& ui = *ui_;
	IfacePiece p[3] = {piece(win_, "small_button_left"), piece(win_, "small_button_mid"), piece(win_, "small_button_right")};
	const bool down = !it.enabled || pressed_ == i || openDrop_ == i;
	const int state = down ? 2 : hover_ == i ? 0 : 1;
	for (IfacePiece& q : p) q.top += (q.height + 1) * state;
	if (it.name == "exit") {
		ui.fill(float(it.r.l), float(it.r.t), float(it.r.w()), float(it.r.h()), hover_ == i ? 0xFFC04040 : 0xFF802020);
	} else if (p[1].valid()) ui.expander(p[0], p[1], p[2], it.r);
	else ui.fill(float(it.r.l), float(it.r.t), float(it.r.w()), float(it.r.h()), 0xFF203060);
	ui.next_layer();
	const int f12 = ui.font(12, -1);
	IfaceRect tr = it.r;
	if (down) tr = tr.offset(2, 2);
	if (it.drop) tr.r -= 14;
	std::string t = it.title;
	if (it.name == "select_file") {
		if (const File* f = const_cast<ScriptEditor*>(this)->cur()) t = f->name + (f->modified ? " *" : "");
	}
	ui.text_centered(f12, t, tr, it.enabled ? kWhite : 0xFFA0A0A0, kBlack);
	if (it.drop) {
		const IfacePiece a = piece(win_, "drop_arrow");
		if (a.valid()) ui.add(a, float(it.r.r - a.width - 6), float(it.r.t + (it.r.h() - a.height) / 2));
	}
	ui.next_layer();
}

// A line with the lexer's colours (ScriptEditBox::run_lexer / find_syntax_id): comments, strings, numbers, keywords,
// game functions, operators, script headings (a name followed by "(" at the start of a line).
void ScriptEditor::drawLine(const File& f, int line, int x, int y, int font) {
	rg::UiRenderer& ui = *ui_;
	const std::string& s = f.lines[size_t(line)];
	// Block comment state at the line start.
	bool inComment = false;
	for (int l = 0; l < line; l++) {
		const std::string& t = f.lines[size_t(l)];
		bool inStr = false;
		for (size_t i = 0; i + 1 <= t.size(); i++) {
			if (inComment) {
				if (t.compare(i, 2, "*/") == 0) inComment = false, i++;
				continue;
			}
			if (inStr) {
				if (t[i] == '\\') i++;
				else if (t[i] == '"') inStr = false;
				continue;
			}
			if (t[i] == '"') inStr = true;
			else if (t.compare(i, 2, "//") == 0) break;
			else if (t.compare(i, 2, "/*") == 0) inComment = true, i++;
		}
	}
	size_t i = 0;
	int px = x;
	auto emit = [&](size_t b, size_t e, uint32_t col) {
		const std::string run = s.substr(b, e - b);
		const int wdt = ui.text_width(font, run);
		if (px + wdt >= textR_.l - 200 && px < textR_.r) ui.text(font, run, float(px), float(y), col);
		px += wdt;
	};
	// The first identifier of the line followed by '(' is a heading when the line starts with a type.
	while (i < s.size()) {
		const size_t b = i;
		if (inComment) {
			const size_t e = s.find("*/", i);
			i = e == std::string::npos ? s.size() : e + 2;
			if (e != std::string::npos) inComment = false;
			emit(b, i, colComments_);
		} else if (s.compare(i, 2, "//") == 0) {
			i = s.size();
			emit(b, i, colComments_);
		} else if (s.compare(i, 2, "/*") == 0) {
			inComment = true;
			i += 2;
			emit(b, i, colComments_);
		} else if (s[i] == '"') {
			i++;
			while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
			i = std::min(s.size(), i + 1);
			emit(b, i, colStrings_);
		} else if (std::isdigit(static_cast<unsigned char>(s[i]))) {
			while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '.')) i++;
			emit(b, i, colNumbers_);
		} else if (isIdent(s[i])) {
			while (i < s.size() && isIdent(s[i])) i++;
			const std::string w = s.substr(b, i - b);
			uint32_t col = colNormal_;
			bool kw = false;
			for (const char* k : kKeywords) kw = kw || w == k;
			if (kw) col = colKeywords_;
			else if (builtins_.count(lower(w))) col = colGame_;
			else {
				size_t k = i;
				while (k < s.size() && s[k] == ' ') k++;
				size_t lead = 0;
				while (lead < s.size() && std::isspace(static_cast<unsigned char>(s[lead]))) lead++;
				if (k < s.size() && s[k] == '(' && lead == 0 && b > 0) col = colHeading_;
			}
			emit(b, i, col);
		} else if (std::isspace(static_cast<unsigned char>(s[i]))) {
			while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
			emit(b, i, colNormal_);
		} else {
			i = nextChar(s, int(i));
			emit(b, i, std::ispunct(static_cast<unsigned char>(s[b])) ? colOperators_ : colNormal_);
		}
	}
}

// ScriptEditBox::on_redraw @a06120: the misc border, the gutter in GREY (break_width + break_padding left of the
// text), the text area in LIGHT_GREY, the breakpoint marks (break_tex), the visible lines, the selection, the cursor.
void ScriptEditor::drawEditBox() {
	rg::UiRenderer& ui = *ui_;
	File* f = cur();
	ui.fill(float(editR_.l), float(editR_.t), float(editR_.w()), float(editR_.h()), colBack_);
	const int gx = textR_.l - breakWidth_ - breakPad_;
	ui.next_layer();
	ui.fill(float(editR_.l), float(editR_.t), float(gx - editR_.l), float(editR_.h()), colBreak_);
	ui.next_layer();
	if (edit_) ui.border(ron::iface_find_border(*edit_, "misc"), editR_);
	ui.next_layer();
	if (!f) return;
	const int font = codeFont();
	const int n = visibleLines();
	const IfacePiece brk = piece(edit_, "break_tex");
	Pos a = f->anchor, b = f->cur;
	if (b < a) std::swap(a, b);
	const int f10 = ui.font(10, -1);
	for (int r = 0; r < n && f->top + r < int(f->lines.size()); r++) {
		const int line = f->top + r, y = textR_.t + r * lineH_;
		// Line numbers in the gutter, then the breakpoint mark.
		ui.text(f10, std::to_string(line + 1), float(editR_.l + 16), float(y + 2), 0xFFE0E0E0);
		if (f->breaks.count(line)) {
			if (brk.valid()) ui.add(brk, float(gx), float(y + (lineH_ - breakWidth_) / 2), float(breakWidth_), float(breakWidth_));
			else ui.fill(float(gx), float(y + 2), float(breakWidth_), float(lineH_ - 4), 0xFFC00000);
		}
		if (a != b && line >= a.line && line <= b.line) {
			const int x0 = line == a.line ? textX(*f, line, a.col) : textR_.l - f->left;
			const int x1 = line == b.line ? textX(*f, line, b.col) : textX(*f, line, int(f->lines[size_t(line)].size())) + charW_;
			const int l = std::max(x0, textR_.l), rr = std::min(x1, textR_.r);
			if (rr > l) ui.fill(float(l), float(y), float(rr - l), float(lineH_), 0xFF6080C0);
		}
	}
	ui.next_layer();
	for (int r = 0; r < n && f->top + r < int(f->lines.size()); r++) drawLine(*f, f->top + r, textR_.l - f->left, textR_.t + r * lineH_, font);
	ui.next_layer();
	// The cursor (blinking at 2 Hz) when no prompt has the keys.
	if (!prompt_.kind && f->cur.line >= f->top && f->cur.line < f->top + n && int(now_seconds() * 2.0) % 2 == 0) {
		const int x = textX(*f, f->cur.line, f->cur.col);
		if (x >= textR_.l && x < textR_.r) ui.fill(float(x), float(textR_.t + (f->cur.line - f->top) * lineH_), 2, float(lineH_), kBlack);
	}
	// A cover over text that ran into the gutter (lines scrolled left).
	ui.next_layer();
	ui.fill(float(editR_.l), float(editR_.t), float(gx - editR_.l), float(editR_.h()), colBreak_);
	ui.fill(float(gx), float(editR_.t), float(textR_.l - gx), float(editR_.h()), colBack_);
	ui.next_layer();
	for (int r = 0; r < n && f->top + r < int(f->lines.size()); r++) {
		const int line = f->top + r, y = textR_.t + r * lineH_;
		ui.text(f10, std::to_string(line + 1), float(editR_.l + 16), float(y + 2), 0xFFE0E0E0);
		if (f->breaks.count(line)) {
			if (brk.valid()) ui.add(brk, float(gx), float(y + (lineH_ - breakWidth_) / 2), float(breakWidth_), float(breakWidth_));
			else ui.fill(float(gx), float(y + 2), float(breakWidth_), float(lineH_ - 4), 0xFFC00000);
		}
	}
	if (edit_) {
		ui.next_layer();
		ui.border(ron::iface_find_border(*edit_, "misc"), editR_);
	}
}

// err_output_win (on_window_redraw: LIGHT_GREY), its close button and output_list.
void ScriptEditor::drawOutput() {
	rg::UiRenderer& ui = *ui_;
	ui.next_window();
	ui.fill(float(outR_.l), float(outR_.t), float(outR_.w()), float(outR_.h()), 0xFFB4B4B4);
	ui.next_layer();
	ui.fill(float(outR_.l), float(outR_.t), float(outR_.w()), 20, 0xFF808080);
	const int f12 = ui.font(12, -1);
	ui.text(f12, "Output", float(outR_.l + 6), float(outR_.t + 3), kWhite);
	ui.fill(float(outCloseR_.l), float(outCloseR_.t), float(outCloseR_.w()), float(outCloseR_.h()), 0xFF802020);
	ui.next_layer();
	ui.text_centered(f12, "X", outCloseR_, kWhite);
	const int f = ui.font(12, -1);
	const ron::FontMetrics* m = ui.font_metrics(f);
	const int rh = (m ? m->font_height : 14) + 2;
	const int rows = std::max(1, outListR_.h() / rh);
	for (int r = 0; r < rows && outTop_ + r < int(out_.size()); r++) {
		const Out& o = out_[size_t(outTop_ + r)];
		const int y = outListR_.t + r * rh;
		if (outTop_ + r == outSel_) ui.fill(float(outListR_.l), float(y), float(outListR_.w()), float(rh), 0xFF6080C0);
		ui.next_layer();
		ui.text(f, o.text, float(outListR_.l + 6), float(y + 1), o.error ? colError_ : kBlack);
		ui.next_layer();
	}
}

void ScriptEditor::drawDrop() {
	rg::UiRenderer& ui = *ui_;
	if (openDrop_ < 0 || openDrop_ >= int(items_.size())) return;
	const Item& it = items_[size_t(openDrop_)];
	const std::vector<std::string> entries = dropEntries(it);
	const int f12 = ui.font(12, -1);
	const ron::FontMetrics* m = ui.font_metrics(f12);
	const int rh = (m ? m->font_height : 14) + 6;
	int wdt = it.r.w();
	for (const std::string& e : entries) wdt = std::max(wdt, ui.text_width(f12, e) + 24);
	const int maxRows = std::max(1, (h_ - it.r.b - 10) / rh);
	const int n = std::min(int(entries.size()), maxRows);
	dropPanel_ = {it.r.l, it.r.l + wdt, it.r.b, it.r.b + n * rh + 6};
	dropRects_.clear();
	ui.next_window();
	ui.fill(float(dropPanel_.l), float(dropPanel_.t), float(dropPanel_.w()), float(dropPanel_.h()), 0xFFD8D8D8);
	ui.next_layer();
	ui.border(ron::iface_find_border(*win_, "thin_border"), dropPanel_);
	ui.next_layer();
	for (int i = 0; i < n; i++) {
		const IfaceRect r{dropPanel_.l + 3, dropPanel_.r - 3, dropPanel_.t + 3 + i * rh, dropPanel_.t + 3 + (i + 1) * rh};
		dropRects_.push_back(r);
		if (entries[size_t(i)].empty()) {
			ui.fill(float(r.l + 4), float(r.t + rh / 2), float(r.w() - 8), 1, 0xFF808080);
			continue;
		}
		const bool on = i == dropHover_;
		if (on) ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), 0xFF203080);
		ui.next_layer();
		const bool sel = it.name == "select_file" && i == curFile_;
		ui.text(f12, (sel ? "> " : "") + entries[size_t(i)], float(r.l + 8), float(r.t + 3), on ? kWhite : kBlack);
		ui.next_layer();
	}
}

// The prompts (the original's msg_box_edit / msg_box_choice / LoadWin / FUNCBROWSER): a centred panel.
void ScriptEditor::drawPrompt() {
	rg::UiRenderer& ui = *ui_;
	const bool list = prompt_.kind == 2 || prompt_.kind == 3;
	const bool twoFields = prompt_.kind == 1 && !prompt_.list.empty();
	const int pw = list ? std::min(w_ - 40, 760) : 520, ph = list ? std::min(h_ - 40, 560) : twoFields ? 210 : 170;
	const IfaceRect P{(w_ - pw) / 2, (w_ + pw) / 2, (h_ - ph) / 2, (h_ + ph) / 2};
	ui.next_window();
	ui.fill(0, 0, float(w_), float(h_), 0x80000000, rg::UiType::ColorBlend);
	ui.next_layer();
	const IfacePiece back = piece(win_, "back");
	ui.fill(float(P.l), float(P.t), float(P.w()), float(P.h()), 0xFF2A2F45);
	(void)back;
	ui.next_layer();
	ui.border(ron::iface_find_border(*win_, "thin_border"), P);
	ui.next_layer();
	const int f14 = ui.font(14, -1), f12 = ui.font(12, -1);
	ui.text(f14, prompt_.title, float(P.l + 16), float(P.t + 12), kWhite, kBlack);
	promptButtons_.clear();
	const int bw = 130, bh = 30;
	for (size_t i = 0; i < prompt_.buttons.size(); i++) {
		const IfaceRect r{P.r - int(prompt_.buttons.size() - i) * (bw + 10) - 6, P.r - int(prompt_.buttons.size() - i) * (bw + 10) - 6 + bw, P.b - bh - 12, P.b - 12};
		promptButtons_.push_back(r);
		Item it;
		it.title = prompt_.buttons[i];
		it.r = r;
		drawButton(it, 1000 + int(i));
	}
	auto field = [&](const IfaceRect& r, const std::string& v, bool focus) {
		ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), 0xFFF0F0F0);
		ui.next_layer();
		ui.text(codeFont(), v, float(r.l + 6), float(r.t + (r.h() - lineH_) / 2), kBlack);
		if (focus && int(now_seconds() * 2.0) % 2 == 0)
			ui.fill(float(r.l + 6 + ui.text_width(codeFont(), v)), float(r.t + 4), 2, float(r.h() - 8), kBlack);
		ui.next_layer();
	};
	promptField_ = promptField2_ = promptList_ = promptGroups_ = {};
	if (prompt_.kind == 1) {
		promptField_ = {P.l + 16, P.r - 16, P.t + 50, P.t + 80};
		field(promptField_, prompt_.value, prompt_.field == 0);
		if (twoFields) {
			ui.text(f12, "Replace with:", float(P.l + 16), float(P.t + 88), kWhite);
			promptField2_ = {P.l + 16, P.r - 16, P.t + 106, P.t + 136};
			field(promptField2_, prompt_.value2, prompt_.field == 1);
		}
	} else if (prompt_.kind == 4) {
		// The question is the title.
	} else if (list) {
		const ron::FontMetrics* m = ui.font_metrics(f12);
		const int rh = (m ? m->font_height : 14) + 4;
		int listTop = P.t + 44;
		if (prompt_.kind == 3) {
			// Search field, the groups on the left, the functions on the right.
			promptField_ = {P.l + 16, P.l + 300, P.t + 44, P.t + 70};
			field(promptField_, prompt_.value, true);
			listTop = P.t + 80;
			promptGroups_ = {P.l + 16, P.l + 250, listTop, P.b - 56};
			ui.fill(float(promptGroups_.l), float(promptGroups_.t), float(promptGroups_.w()), float(promptGroups_.h()), 0xFFD8D8D8);
			ui.next_layer();
			const int gRows = promptGroups_.h() / rh;
			const int gTop = std::max(0, std::min(prompt_.group - gRows + 1, int(funcGroups_.size()) - gRows));
			for (int r = 0; r < gRows && gTop + r < int(funcGroups_.size()); r++) {
				const int y = promptGroups_.t + r * rh;
				if (gTop + r == prompt_.group) ui.fill(float(promptGroups_.l), float(y), float(promptGroups_.w()), float(rh), 0xFF203080);
				ui.next_layer();
				ui.text(f12, funcGroups_[size_t(gTop + r)].name, float(promptGroups_.l + 6), float(y + 2), gTop + r == prompt_.group ? kWhite : kBlack);
				ui.next_layer();
			}
			// The list: the group's functions matching the search text.
			prompt_.list.clear();
			const std::string q = lower(prompt_.value);
			if (prompt_.group >= 0 && prompt_.group < int(funcGroups_.size()))
				for (const auto& fn : funcGroups_[size_t(prompt_.group)].funcs)
					if (q.empty() || lower(fn.first).find(q) != std::string::npos) prompt_.list.push_back({fn.second, fn.second});
			if (prompt_.sel >= int(prompt_.list.size())) prompt_.sel = int(prompt_.list.size()) - 1;
			promptList_ = {P.l + 260, P.r - 16, listTop, P.b - 56};
		} else promptList_ = {P.l + 16, P.r - 16, listTop, P.b - 56};
		ui.fill(float(promptList_.l), float(promptList_.t), float(promptList_.w()), float(promptList_.h()), 0xFFE8E8E8);
		ui.next_layer();
		const int rows = std::max(1, promptList_.h() / rh);
		if (prompt_.sel >= 0) {
			if (prompt_.sel < prompt_.top) prompt_.top = prompt_.sel;
			if (prompt_.sel >= prompt_.top + rows) prompt_.top = prompt_.sel - rows + 1;
		}
		prompt_.top = std::clamp(prompt_.top, 0, std::max(0, int(prompt_.list.size()) - rows));
		for (int r = 0; r < rows && prompt_.top + r < int(prompt_.list.size()); r++) {
			const int y = promptList_.t + r * rh;
			if (prompt_.top + r == prompt_.sel) ui.fill(float(promptList_.l), float(y), float(promptList_.w()), float(rh), 0xFF203080);
			ui.next_layer();
			ui.text(f12, prompt_.list[size_t(prompt_.top + r)].first, float(promptList_.l + 6), float(y + 2),
			        prompt_.top + r == prompt_.sel ? kWhite : kBlack);
			ui.next_layer();
		}
		if (prompt_.list.empty()) ui.text(f12, prompt_.kind == 2 ? "(no .bhs file found)" : "(no function)", float(promptList_.l + 6), float(promptList_.t + 4), 0xFF606060);
	}
}

// ---------------------------------------------------------------- input

void ScriptEditor::mouseMoved(int x, int y) {
	hover_ = -1;
	if (prompt_.kind) {
		for (size_t i = 0; i < promptButtons_.size(); i++)
			if (promptButtons_[i].contains(x, y)) hover_ = 1000 + int(i);
		return;
	}
	if (openDrop_ >= 0) {
		dropHover_ = -1;
		for (size_t i = 0; i < dropRects_.size(); i++)
			if (dropRects_[i].contains(x, y)) dropHover_ = int(i);
		// Moving onto another drop button opens it (menu bar behaviour).
		for (size_t i = 0; i < items_.size(); i++)
			if (items_[i].r.contains(x, y) && items_[i].drop && items_[i].enabled && int(i) != openDrop_) openDrop_ = int(i), dropHover_ = -1;
		return;
	}
	for (size_t i = 0; i < items_.size(); i++)
		if (items_[i].r.contains(x, y)) hover_ = int(i);
}

void ScriptEditor::mouseDown(int x, int y, int clicks) {
	File* f = cur();
	if (prompt_.kind) {
		for (size_t i = 0; i < promptButtons_.size(); i++)
			if (promptButtons_[i].contains(x, y)) {
				click();
				Prompt p = prompt_;
				prompt_.kind = 0;
				// The callbacks read prompt_: keep its values while they run.
				prompt_ = p;
				prompt_.kind = 0;
				if (p.done) p.done(int(i));
				return;
			}
		if (promptField2_.contains(x, y)) prompt_.field = 1;
		else if (promptField_.contains(x, y)) prompt_.field = 0;
		const int f12 = ui_->font(12, -1);
		const ron::FontMetrics* m = ui_->font_metrics(f12);
		const int rh = (m ? m->font_height : 14) + 4;
		if (promptGroups_.contains(x, y)) {
			const int gRows = promptGroups_.h() / rh;
			const int gTop = std::max(0, std::min(prompt_.group - gRows + 1, int(funcGroups_.size()) - gRows));
			const int g = gTop + (y - promptGroups_.t) / rh;
			if (g >= 0 && g < int(funcGroups_.size())) prompt_.group = g, prompt_.sel = 0, prompt_.top = 0;
		}
		if (promptList_.contains(x, y)) {
			const int s = prompt_.top + (y - promptList_.t) / rh;
			if (s >= 0 && s < int(prompt_.list.size())) {
				prompt_.sel = s;
				if (clicks >= 2) {
					Prompt p = prompt_;
					prompt_.kind = 0;
					if (p.done) p.done(0);
				}
			}
		}
		return;
	}
	if (openDrop_ >= 0) {
		const Item it = items_[size_t(openDrop_)];
		int entry = -1;
		for (size_t i = 0; i < dropRects_.size(); i++)
			if (dropRects_[i].contains(x, y)) entry = int(i);
		const bool onButton = it.r.contains(x, y);
		openDrop_ = -1;
		if (entry >= 0) {
			click();
			dropChoose(it, entry);
		}
		if (entry >= 0 || onButton) return;
	}
	for (size_t i = 0; i < items_.size(); i++) {
		if (!items_[i].r.contains(x, y)) continue;
		if (!items_[i].enabled) {
			command(items_[i].name);
			return;
		}
		click();
		if (items_[i].drop) {
			openDrop_ = int(i), dropHover_ = -1;
			return;
		}
		pressed_ = int(i);
		return;
	}
	if (outputOn_ && outR_.contains(x, y)) {
		if (outCloseR_.contains(x, y)) {
			outputOn_ = false;
			return;
		}
		const int fo = ui_->font(12, -1);
		const ron::FontMetrics* m = ui_->font_metrics(fo);
		const int rh = (m ? m->font_height : 14) + 2;
		const int s = outTop_ + (y - outListR_.t) / rh;
		if (y >= outListR_.t && s >= 0 && s < int(out_.size())) {
			outSel_ = s;
			if (out_[size_t(s)].line >= 0) goToLine(out_[size_t(s)].line);
		}
		return;
	}
	if (!f || !editR_.contains(x, y)) return;
	const int gx = textR_.l - breakWidth_ - breakPad_;
	if (x < gx + breakWidth_ + breakPad_) {
		// ScriptEditBox::toggle_breakpoint: a click in the gutter.
		const int line = f->top + (y - textR_.t) / std::max(1, lineH_);
		if (line >= 0 && line < int(f->lines.size()) && !f->breaks.erase(line)) f->breaks.insert(line);
		return;
	}
	const Pos p = posAt(x, y);
	if (clicks == 2) {  // a word
		const std::string& s = f->lines[size_t(p.line)];
		int a = p.col, b = p.col;
		while (a > 0 && isIdent(s[size_t(a - 1)])) a--;
		while (b < int(s.size()) && isIdent(s[size_t(b)])) b++;
		f->anchor = {p.line, a};
		f->cur = {p.line, b};
		return;
	}
	if (clicks >= 3) {
		f->anchor = {p.line, 0};
		f->cur = {p.line, int(f->lines[size_t(p.line)].size())};
		return;
	}
	moveCursor(p, false);
	selecting_ = true;
}

void ScriptEditor::mouseDragged(int x, int y) {
	if (!selecting_ || !cur()) return;
	File* f = cur();
	if (y < textR_.t && f->top > 0) f->top--;
	if (y >= textR_.b && f->top + visibleLines() < int(f->lines.size())) f->top++;
	moveCursor(posAt(x, std::clamp(y, textR_.t, textR_.b - 1)), true);
}

void ScriptEditor::mouseUp(int x, int y) {
	selecting_ = false;
	if (pressed_ >= 0 && pressed_ < int(items_.size())) {
		const Item it = items_[size_t(pressed_)];
		pressed_ = -1;
		if (it.r.contains(x, y)) command(it.name);
	}
	pressed_ = -1;
}

void ScriptEditor::scroll(int dy) {
	if (prompt_.kind == 2 || prompt_.kind == 3) {
		prompt_.top = std::max(0, prompt_.top - dy * 3);
		if (prompt_.sel >= 0) prompt_.sel = std::clamp(prompt_.sel - dy * 3, 0, std::max(0, int(prompt_.list.size()) - 1));
		return;
	}
	if (prompt_.kind || openDrop_ >= 0) return;
	if (outputOn_) {
		Pt m;
		(void)m;
	}
	File* f = cur();
	if (!f) return;
	f->top = std::clamp(f->top - dy * 3, 0, std::max(0, int(f->lines.size()) - 1));
}

void ScriptEditor::textInput(const std::string& utf8) {
	if (suppressText_) {
		suppressText_ = false;
		return;
	}
	if (utf8.empty() || static_cast<unsigned char>(utf8[0]) < 32) return;
	if (prompt_.kind == 1 || prompt_.kind == 3) {
		std::string& v = prompt_.field == 1 ? prompt_.value2 : prompt_.value;
		if (v.size() < 200) v += utf8;
		if (prompt_.kind == 3) prompt_.sel = 0, prompt_.top = 0;
		return;
	}
	if (prompt_.kind || openDrop_ >= 0) return;
	insertText(utf8);
}

// ScriptEditBox::on_key_click @a05710 and the editor's shortcuts.
void ScriptEditor::key(const KeyEvent& e) {
	if (!e.down) return;
	const uint32_t c = e.ch;
	const bool shift = (e.modifierFlags & NSEventModifierFlagShift) != 0;
	const bool mod = modKey(e.modifierFlags);
	suppressText_ = mod;  // Command / Control + a letter: a shortcut, not text
	if (prompt_.kind) {
		if (e.keyCode == kKeyEscape || c == 27) {
			prompt_.kind = 0;
			return;
		}
		if (c == '\r' || c == 3) {
			Prompt p = prompt_;
			prompt_.kind = 0;
			if (p.done) p.done(0);
			return;
		}
		if (c == '\t' && !prompt_.list.empty() && prompt_.kind == 1) prompt_.field ^= 1;
		if (c == 127 || c == 8) {
			std::string& v = prompt_.field == 1 ? prompt_.value2 : prompt_.value;
			if (!v.empty()) v.erase(size_t(prevChar(v, int(v.size()))));
		}
		if (mod && c == 'v') {
			std::string& v = prompt_.field == 1 ? prompt_.value2 : prompt_.value;
			const std::string t = clipboard_text();
			v += t.substr(0, t.find_first_of("\r\n"));
		}
		if (prompt_.kind == 2 || prompt_.kind == 3) {
			const int n = int(prompt_.list.size());
			if (c == NSUpArrowFunctionKey) prompt_.sel = std::max(0, prompt_.sel - 1);
			if (c == NSDownArrowFunctionKey) prompt_.sel = std::min(n - 1, prompt_.sel + 1);
			if (c == NSPageUpFunctionKey) prompt_.sel = std::max(0, prompt_.sel - 15);
			if (c == NSPageDownFunctionKey) prompt_.sel = std::min(n - 1, prompt_.sel + 15);
		}
		return;
	}
	if (openDrop_ >= 0) {
		if (e.keyCode == kKeyEscape || c == 27) openDrop_ = -1;
		return;
	}
	File* f = cur();
	if (mod) {
		switch (c) {
			case 's': command(shift ? "save_as" : "save"); return;
			case 'o': command("load"); return;
			case 'n': command("new"); return;
			case 'z': command(shift ? "redo" : "undo"); return;
			case 'y': command("redo"); return;
			case 'c': command("copy"); return;
			case 'x': command("cut"); return;
			case 'v': command("paste"); return;
			case 'a': command("select_all"); return;
			case 'f': command("find"); return;
			case 'g': command(shift ? "scroll_to_line" : "find_next"); return;
			case 'h': command("replace"); return;
			case 'l': command("scroll_to_line"); return;
			case 'w': command("close"); return;
			case 'b': command("toggle_break"); return;
			case 'i': command("insert_func"); return;
			case 't': command("insert_trigger"); return;
			default: break;
		}
	}
	if (c == NSF1FunctionKey + 6) {  // F7: Compile
		command("compile");
		return;
	}
	if (c == NSF1FunctionKey + 2) {  // F3: Find Next
		command("find_next");
		return;
	}
	if (c == NSF1FunctionKey + 8) {  // F9: Toggle Breakpoint
		command("toggle_break");
		return;
	}
	if (!f) return;
	const std::string& line = f->lines[size_t(f->cur.line)];
	Pos p = f->cur;
	switch (c) {
		case NSLeftArrowFunctionKey:
			if (!shift && hasSelection()) {
				Pos a = f->anchor, b = f->cur;
				if (b < a) std::swap(a, b);
				moveCursor(a, false);
				return;
			}
			if (p.col > 0) p.col = mod ? 0 : prevChar(line, p.col);
			else if (p.line > 0) p.line--, p.col = int(f->lines[size_t(p.line)].size());
			moveCursor(p, shift);
			return;
		case NSRightArrowFunctionKey:
			if (!shift && hasSelection()) {
				Pos a = f->anchor, b = f->cur;
				if (b < a) std::swap(a, b);
				moveCursor(b, false);
				return;
			}
			if (p.col < int(line.size())) p.col = mod ? int(line.size()) : nextChar(line, p.col);
			else if (p.line + 1 < int(f->lines.size())) p.line++, p.col = 0;
			moveCursor(p, shift);
			return;
		case NSUpArrowFunctionKey:
		case NSDownArrowFunctionKey: {
			const int x = textX(*f, p.line, p.col);
			p.line += c == NSUpArrowFunctionKey ? (mod ? -p.line : -1) : (mod ? int(f->lines.size()) : 1);
			p.line = std::clamp(p.line, 0, int(f->lines.size()) - 1);
			const int y = textR_.t + (p.line - f->top) * lineH_ + 1;
			const int oldTop = f->top;
			f->top = std::min(f->top, p.line);
			p.col = posAt(x, textR_.t + (p.line - f->top) * lineH_ + 1).col;
			f->top = oldTop;
			(void)y;
			moveCursor(p, shift);
			return;
		}
		case NSPageUpFunctionKey:
		case NSPageDownFunctionKey:
			p.line += (c == NSPageUpFunctionKey ? -1 : 1) * visibleLines();
			f->top = std::clamp(f->top + (c == NSPageUpFunctionKey ? -1 : 1) * visibleLines(), 0, std::max(0, int(f->lines.size()) - 1));
			moveCursor(p, shift);
			return;
		case NSHomeFunctionKey: {
			// First non-blank, then the line start.
			int k = 0;
			while (k < int(line.size()) && line[size_t(k)] == ' ') k++;
			p.col = p.col == k ? 0 : k;
			if (mod) p = {0, 0};
			moveCursor(p, shift);
			return;
		}
		case NSEndFunctionKey:
			p.col = int(line.size());
			if (mod) p = {int(f->lines.size()) - 1, int(f->lines.back().size())};
			moveCursor(p, shift);
			return;
		case 127:
		case 8:
			if (hasSelection()) {
				snapshot(*f);
				deleteSelection();
			} else if (p.col > 0 || p.line > 0) {
				f->anchor = p.col > 0 ? Pos{p.line, prevChar(line, p.col)} : Pos{p.line - 1, int(f->lines[size_t(p.line - 1)].size())};
				snapshot(*f);
				deleteSelection();
			}
			ensureVisible();
			return;
		case NSDeleteFunctionKey:
			if (hasSelection()) {
				snapshot(*f);
				deleteSelection();
			} else if (p.col < int(line.size()) || p.line + 1 < int(f->lines.size())) {
				f->anchor = p.col < int(line.size()) ? Pos{p.line, nextChar(line, p.col)} : Pos{p.line + 1, 0};
				snapshot(*f);
				deleteSelection();
			}
			return;
		case '\r':
		case 3: {
			// A new line keeps the indentation (and adds a level after an opening brace).
			int k = 0;
			while (k < int(line.size()) && line[size_t(k)] == ' ') k++;
			std::string ind(size_t(std::min(k, p.col)), ' ');
			if (p.col > 0 && line[size_t(p.col - 1)] == '{') ind += "  ";
			insertText("\n" + ind);
			return;
		}
		case '\t':
			if (hasSelection() && f->anchor.line != f->cur.line) {
				// Indent / unindent the selected lines.
				snapshot(*f);
				const int a = std::min(f->anchor.line, f->cur.line), b = std::max(f->anchor.line, f->cur.line);
				for (int l = a; l <= b; l++) {
					std::string& s = f->lines[size_t(l)];
					if (shift) s.erase(0, std::min<size_t>(2, s.find_first_not_of(' ') == std::string::npos ? s.size() : s.find_first_not_of(' ')));
					else s.insert(0, "  ");
				}
				f->anchor.col = std::min(f->anchor.col, int(f->lines[size_t(f->anchor.line)].size()));
				f->cur.col = std::min(f->cur.col, int(f->lines[size_t(f->cur.line)].size()));
				return;
			}
			insertText("  ");
			return;
		default: break;
	}
	if (e.keyCode == kKeyEscape || c == 27) {
		if (outputOn_) outputOn_ = false;
		else command("exit");
	}
}

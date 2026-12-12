#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "assets/chunk.hpp"
#include "assets/strings.hpp"
#include "assets/tga.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb/stb_truetype.h"

namespace ron::gfx {

namespace {

struct TypeInfo {
	int pipe;  // 0 none, 1 alpha, 2 alphasat, 3 add, 4 multiply
	int mode;
	int test;  // 0 none, 1 greater, 2 greater-equal
	float ref;
};

TypeInfo type_info(UiType t) {
	switch (t) {
		case UiType::Normal: return {0, 0, 0, 0};
		case UiType::Alpha:
		case UiType::Alpha2: return {1, 0, 1, 0};
		case UiType::ColorAlpha: return {2, 0, 1, 0};
		case UiType::Highlight: return {0, 1, 0, 0};
		case UiType::AlphaHighlight: return {1, 2, 1, 0};
		case UiType::ColorBlend: return {1, 3, 0, 0};
		case UiType::ColorAlphaMod: return {1, 0, 0, 0};
		case UiType::AddFB: return {3, 4, 0, 0};
		case UiType::Text: return {1, 0, 2, 8.0f / 255.0f};
		case UiType::Multiply: return {4, 0, 0, 0};
	}
	return {1, 0, 1, 0};
}

}  // namespace

// ---------------------------------------------------------------- fonts

// fonts.xml names system fonts (Georgia, Arial) that Windows installs; take the same family from the system font
// folders, with the style's bold / italic face when there is one.
static bool file_exists(const std::string& p) {
	if (FILE* f = std::fopen(p.c_str(), "rb")) {
		std::fclose(f);
		return true;
	}
	return false;
}

static std::string system_font_path(const std::string& name, const std::string& style) {
	if (name.empty()) return {};
	const bool b = style.find('B') != std::string::npos, i = style.find('I') != std::string::npos;
#ifdef _WIN32
	// Windows file names: georgia.ttf, georgiab.ttf (bold), georgiai.ttf (italic), georgiaz.ttf (bold italic);
	// arial.ttf, arialbd.ttf, ariali.ttf, arialbi.ttf.
	std::string base = to_lower(name);
	base.erase(std::remove(base.begin(), base.end(), ' '), base.end());
	std::vector<std::string> names;
	if (base == "arial") names = {b && i ? "arialbi" : b ? "arialbd" : i ? "ariali" : "arial", "arial"};
	else if (base == "timesnewroman") names = {b && i ? "timesbi" : b ? "timesbd" : i ? "timesi" : "times", "times"};
	else if (base == "msmincho") names = {"msmincho", "msgothic"};
	else names = {b && i ? base + "z" : b ? base + "b" : i ? base + "i" : base, base};
	const char* windir = std::getenv("WINDIR");
	const std::string dir = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
	for (const std::string& n : names) {
		for (const char* ext : {".ttf", ".TTF", ".ttc"}) {
			if (file_exists(dir + n + ext)) return dir + n + ext;
		}
	}
	return {};
#else
	std::vector<std::string> names;
	const std::string face = b && i ? " Bold Italic" : b ? " Bold" : i ? " Italic" : "";
	if (!face.empty()) names.push_back(name + face);
	names.push_back(name);
	for (const char* dir : {"/System/Library/Fonts/Supplemental/", "/System/Library/Fonts/", "/Library/Fonts/",
	                        "/usr/share/fonts/truetype/msttcorefonts/"}) {
		for (const std::string& n : names) {
			for (const char* ext : {".ttf", ".TTF"}) {
				if (file_exists(std::string(dir) + n + ext)) return std::string(dir) + n + ext;
			}
		}
	}
	return {};
#endif
}

UiFont::~UiFont() { delete static_cast<stbtt_fontinfo*>(stb_); }

// Glyphs the fonts.xml face lacks (the Chinese, Japanese and Korean fonts.xml files still name Georgia: Windows fills
// the gap by font linking). One shared fallback face per script, loaded on first use from the system fonts.
namespace {
struct Fallback {
	Bytes bytes;
	stbtt_fontinfo info{};
	bool ok = false, tried = false;
};
bool is_hangul(uint32_t cp) {
	return (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F);
}
stbtt_fontinfo* fallback_face(uint32_t cp) {
	static Fallback fb[2];
	Fallback& f = fb[is_hangul(cp) ? 1 : 0];
	if (!f.tried) {
		f.tried = true;
		std::vector<std::string> paths;
#ifdef _WIN32
		const char* windir = std::getenv("WINDIR");
		const std::string dir = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
		if (is_hangul(cp)) paths = {dir + "malgun.ttf", dir + "gulim.ttc"};
		else paths = {dir + "msjh.ttc", dir + "msyh.ttc", dir + "msgothic.ttc", dir + "simsun.ttc"};
#else
		if (is_hangul(cp)) paths = {"/System/Library/Fonts/AppleSDGothicNeo.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"};
		else paths = {"/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/STHeiti Medium.ttc",
		              "/System/Library/Fonts/STHeiti Light.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"};
#endif
		for (const std::string& p : paths) {
			if (!file_exists(p)) continue;
			try {
				f.bytes = read_file(p);
			} catch (...) {
				continue;
			}
			const int off = stbtt_GetFontOffsetForIndex(f.bytes.data(), 0);
			if (off >= 0 && stbtt_InitFont(&f.info, f.bytes.data(), off)) {
				f.ok = true;
				break;
			}
		}
	}
	return f.ok && stbtt_FindGlyphIndex(&f.info, int(cp)) ? &f.info : nullptr;
}
}  // namespace

bool UiFont::init(const GameFiles& files, const FontEntry& entry, float scale) {
	std::string path = entry.file.empty() ? std::string() : files.resolve(entry.file);
	if (path.empty()) path = system_font_path(entry.name, entry.style);
	if (path.empty()) path = files.resolve("Data/Fonts/arial.ttf");
	if (path.empty()) path = system_font_path("Arial", entry.style);
	if (path.empty()) return false;
	entry_ = entry;
	scale_ = scale;
	ttf_bytes_ = read_file(path);
	face_ = parse_ttf(Bytes(ttf_bytes_));
	metrics_ = ttf_metrics(face_, entry.size);
	auto* info = new stbtt_fontinfo;
	if (!stbtt_InitFont(info, ttf_bytes_.data(), stbtt_GetFontOffsetForIndex(ttf_bytes_.data(), 0))) {
		delete info;
		return false;
	}
	stb_ = info;
	stb_scale_ = stbtt_ScaleForMappingEmToPixels(info, float(entry.size) * scale);
	page_size_ = scale > 1.5f ? 512 : 256;
	return true;
}

int UiFont::advance(uint32_t cp) const {
	if (cp < 0x20) return 0;
	if (cp >= 0x1100 && !face_.glyph_index(cp)) {
		if (stbtt_fontinfo* fb = fallback_face(cp)) {
			int adv = 0, lsb = 0;
			stbtt_GetCodepointHMetrics(fb, int(cp), &adv, &lsb);
			return int(std::lround(adv * stbtt_ScaleForMappingEmToPixels(fb, float(entry_.size))));
		}
	}
	return ttf_advance(face_, entry_.size, cp) + ((entry_.bits & kFontOutline) ? 1 : 0);
}

const UiFont::Glyph& UiFont::glyph(uint32_t cp) {
	auto it = glyphs_.find(cp);
	if (it != glyphs_.end()) return it->second;
	Glyph g;
	auto* info = static_cast<stbtt_fontinfo*>(stb_);
	int gi = info && cp >= 0x20 ? stbtt_FindGlyphIndex(info, int(cp)) : 0;
	float sc = stb_scale_;
	if (!gi && cp >= 0x1100) {
		if (stbtt_fontinfo* fb = fallback_face(cp)) {
			info = fb;
			gi = stbtt_FindGlyphIndex(fb, int(cp));
			sc = stbtt_ScaleForMappingEmToPixels(fb, float(entry_.size) * scale_);
		}
	}
	const float stb_scale_ = sc;  // the face's scale (the fallback face's for borrowed glyphs)
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	if (gi) stbtt_GetGlyphBitmapBox(info, gi, stb_scale_, stb_scale_, &x0, &y0, &x1, &y1);
	if (gi && x1 > x0 && y1 > y0) {
		// The bitmap's ink box with a 1-pixel margin; the ink's left edge goes to the cell's left edge (bitmap_left
		// dropped, D3D11GLFont / FontRenderManager::render_character_info), its top at Ascent - bitmap_top.
		const int w = x1 - x0 + 2, h = y1 - y0 + 2;
		const int top = -y0 + 1;  // y-up pixels of the bitmap's top row above the baseline
		std::vector<uint8_t> cov(size_t(w) * size_t(h), 0);
		stbtt_MakeGlyphBitmap(info, cov.data() + w + 1, x1 - x0, y1 - y0, w, stb_scale_, stb_scale_, gi);
		if (pen_x_ + w + 1 > page_size_) pen_x_ = 4, pen_y_ += row_h_ + 1, row_h_ = 0;
		if (pages_.empty() || pen_y_ + h + 1 > page_size_) {
			std::vector<uint8_t> clear(size_t(page_size_) * size_t(page_size_) * 4, 0);
			pages_.push_back({make_rgba(page_size_, page_size_, clear.data()), page_size_, page_size_});
			pen_x_ = pen_y_ = 4, row_h_ = 0;
		}
		std::vector<uint8_t> rgba(size_t(w) * size_t(h) * 4);
		for (size_t i = 0; i < cov.size(); i++) rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255, rgba[i * 4 + 3] = cov[i];
		update_texture(pages_.back().tex, pen_x_, pen_y_, w, h, rgba.data());
		g.page = int(pages_.size()) - 1;
		g.x = pen_x_, g.y = pen_y_, g.w = w, g.h = h;
		g.top_px = int(std::lround(metrics_.ascent * scale_)) - top;
		pen_x_ += w + 1;
		row_h_ = std::max(row_h_, h);
	}
	return glyphs_[cp] = g;
}

// ---------------------------------------------------------------- renderer

bool UiRenderer::init(const GameFiles* files, const IfaceLayout* layout, std::string& error) {
	files_ = files;
	layout_ = layout;
	itxt_ = std::make_unique<InterfaceTxt>(load_interface_txt(*files));
	backend_ = ui_backend_init(error);
	if (!backend_) return false;
	const uint8_t white[4] = {255, 255, 255, 255};
	white_ = {make_rgba(1, 1, white), 1, 1};
	return true;
}

void UiRenderer::set_skin(const std::string& code) {
	if (code == skin_) return;
	skin_ = code;
	for (const char* id : {"TEX_CIV", "TEX_LIBRARY_BACK", "TEX_LIBRARY_BACK2"}) textures_.erase(id);
}

const UiTexture* UiRenderer::texture(const std::string& id) {
	if (id.empty() || id == "TEX_NONE") return nullptr;
	auto it = textures_.find(id);
	if (it != textures_.end()) return it->second.tex ? &it->second : nullptr;
	auto ex = extra_texloads_.find(id);
	std::string file = ex != extra_texloads_.end() ? ex->second : layout_->texload_file(id);
	if (id == "TEX_CIV" || id == "TEX_LIBRARY_BACK" || id == "TEX_LIBRARY_BACK2") file = iface_skin_file(file, skin_);
	UiTexture t;
	const std::string key = to_lower(file);
	auto ft = file_textures_.find(key);
	if (ft != file_textures_.end()) {
		t = ft->second;
	} else if (!file.empty() && !files_->resolve(file).empty()) {
		try {
			const Image img = parse_tga(read_file(files_->resolve(file)));
			t = {make_rgba(img.width, img.height, img.rgba.data()), img.width, img.height};
		} catch (const std::exception& e) {
			std::fprintf(stderr, "UI atlas %s: %s\n", file.c_str(), e.what());
		}
		file_textures_[key] = t;
	}
	textures_[id] = t;
	return t.tex ? &textures_[id] : nullptr;
}

void UiRenderer::add_texload(const std::string& id, const std::string& file) {
	extra_texloads_[id] = normalize_game_path(file);
	textures_.erase(id);
}

void UiRenderer::release(const std::string& id) {
	auto ex = extra_texloads_.find(id);
	const std::string file = ex != extra_texloads_.end() ? ex->second : layout_->texload_file(id);
	textures_.erase(id);
	file_textures_.erase(to_lower(file));
}

void UiRenderer::set_texture(const std::string& key, TexRef tex, int w, int h) { textures_[key] = {tex, w, h}; }

const UiTexture* UiRenderer::file_texture(const std::string& game_path, std::string* id) {
	const std::string key = "file:" + to_lower(game_path);
	if (id) *id = key;
	auto it = textures_.find(key);
	if (it != textures_.end()) return it->second.tex ? &it->second : nullptr;
	UiTexture t;
	if (!files_->resolve(game_path).empty()) {
		try {
			const Image img = parse_tga(read_file(files_->resolve(game_path)));
			t = {make_rgba(img.width, img.height, img.rgba.data()), img.width, img.height};
		} catch (const std::exception& e) {
			std::fprintf(stderr, "UI texture %s: %s\n", game_path.c_str(), e.what());
		}
	}
	textures_[key] = t;
	return t.tex ? &textures_[key] : nullptr;
}

void UiRenderer::begin(int ui_w, int ui_h, float scale, int font_res_w) {
	w_ = ui_w, h_ = ui_h, scale_ = scale;
	depth = 0;
	quads_.clear();
	seq_ = 0;
	const int res_w = font_res_w > 0 ? font_res_w : ui_w;
	if (fonts_res_width_ != res_w || fonts_scale_ != scale) {
		const FontsXml fx = load_fonts_xml(*files_, current_language(), res_w);
		if (fx.res != fonts_xml_.res || fonts_scale_ != scale || fonts_.empty()) {
			fonts_xml_ = fx;
			fonts_.clear();
			fonts_.resize(fonts_xml_.fonts.size());
			file_fonts_.clear();
		}
		fonts_res_width_ = res_w;
		fonts_scale_ = scale;
	}
}

void UiRenderer::push(const UiTexture* tex, const float xy[8], const float uv[8], uint32_t c, UiType t, bool point, bool text) {
	Quad q;
	q.depth = depth;
	q.seq = seq_++;
	q.text = text;
	q.tex = tex ? tex : &white_;
	q.type = t;
	q.point = point;
	for (int i = 0; i < 4; i++) q.v[i] = {xy[i * 2], xy[i * 2 + 1], tex ? uv[i * 2] : 0.5f, tex ? uv[i * 2 + 1] : 0.5f, c};
	quads_.push_back(q);
}

void UiRenderer::push_rect(const UiTexture* tex, float sx, float sy, float sw, float sh, float x, float y, float w, float h,
                           uint32_t c, UiType t, bool text) {
	if (w <= 0 || h <= 0) return;
	const float xy[8] = {x, y, x + w, y, x + w, y + h, x, y + h};
	const float uv[8] = {sx, sy, sx + sw, sy, sx + sw, sy + sh, sx, sy + sh};
	// Unstretched pieces are point-sampled so that integer backing scales double pixels exactly.
	const bool point = !smooth_ && std::fabs(w - sw) < 0.01f && std::fabs(h - sh) < 0.01f;
	if (!point && !text && tex && sw >= 2 && sh >= 2) {
		// Bilinear: keep the samples inside the piece so the atlas neighbours (guide lines, other pieces) don't bleed in.
		const float uvi[8] = {sx + 0.5f, sy + 0.5f, sx + sw - 0.5f, sy + 0.5f, sx + sw - 0.5f, sy + sh - 0.5f, sx + 0.5f, sy + sh - 0.5f};
		push(tex, xy, uvi, c, t, false, text);
		return;
	}
	push(tex, xy, uv, c, t, point || text, text);
}

void UiRenderer::add(const IfacePiece& p, float x, float y, float w, float h, uint32_t c, UiType t) {
	if (!p.valid()) return;
	add_sub(p, 0, 0, float(p.width), float(p.height), x, y, w > 0 ? w : float(p.width), h > 0 ? h : float(p.height), c, t);
}

void UiRenderer::add_sub(const IfacePiece& p, float sx, float sy, float sw, float sh, float x, float y, float w, float h, uint32_t c,
                         UiType t) {
	const UiTexture* tex = texture(p.texture);
	if (!tex) return;
	push_rect(tex, float(p.left) + sx, float(p.top) + sy, sw, sh, x, y, w, h, c, t);
}

void UiRenderer::add_quad(const std::string& tex_id, const float xy[8], const float uv[8], uint32_t c, UiType t, bool point) {
	const UiTexture* tex = tex_id.empty() ? nullptr : texture(tex_id);
	if (!tex_id.empty() && !tex) return;
	push(tex, xy, uv, c, t, point, false);
}

void UiRenderer::fill(float x, float y, float w, float h, uint32_t c, UiType t) {
	if (w <= 0 || h <= 0) return;
	const float xy[8] = {x, y, x + w, y, x + w, y + h, x, y + h};
	const float uv[8] = {};
	push(nullptr, xy, uv, c, t, true, false);
}

void UiRenderer::frame(float x, float y, float w, float h, uint32_t c) {
	fill(x, y, w, 1, c);
	fill(x, y + h - 1, w, 1, c);
	fill(x, y + 1, 1, h - 2, c);
	fill(x + w - 1, y + 1, 1, h - 2, c);
}

void UiRenderer::tile(const IfacePiece& p, const IfaceRect& r, uint32_t c, UiType t) {
	if (!p.valid() || p.width <= 0 || p.height <= 0) return;
	const UiTexture* tex = texture(p.texture);
	if (!tex) return;
	for (int y = r.t; y < r.b; y += p.height) {
		for (int x = r.l; x < r.r; x += p.width) {
			const int w = std::min(p.width, r.r - x), h = std::min(p.height, r.b - y);
			push_rect(tex, float(p.left), float(p.top), float(w), float(h), float(x), float(y), float(w), float(h), c, t);
		}
	}
}

void UiRenderer::border(const IfaceBorder& b, const IfaceRect& r, uint32_t c, UiType t) {
	const IfacePiece *c0 = &b.slot[0], *c1 = &b.slot[1], *c2 = &b.slot[2], *c3 = &b.slot[3];
	const IfacePiece *e0 = &b.slot[4], *e1 = &b.slot[5], *e2 = &b.slot[6], *e3 = &b.slot[7];
	auto wd = [](const IfacePiece* p) { return p->valid() ? p->width : 0; };
	auto ht = [](const IfacePiece* p) { return p->valid() ? p->height : 0; };
	if (e0->valid()) tile(*e0, {r.l + wd(c0), r.r - wd(c1), r.t, r.t + ht(e0)}, c, t);
	if (e2->valid()) tile(*e2, {r.l + wd(c3), r.r - wd(c2), r.b - ht(e2), r.b}, c, t);
	if (e3->valid()) tile(*e3, {r.l, r.l + wd(e3), r.t + ht(c0), r.b - ht(c3)}, c, t);
	if (e1->valid()) tile(*e1, {r.r - wd(e1), r.r, r.t + ht(c1), r.b - ht(c2)}, c, t);
	if (c0->valid()) add(*c0, float(r.l), float(r.t), 0, 0, c, t);
	if (c1->valid()) add(*c1, float(r.r - wd(c1)), float(r.t), 0, 0, c, t);
	if (c2->valid()) add(*c2, float(r.r - wd(c2)), float(r.b - ht(c2)), 0, 0, c, t);
	if (c3->valid()) add(*c3, float(r.l), float(r.b - ht(c3)), 0, 0, c, t);
}

void UiRenderer::expander(const IfacePiece& l, const IfacePiece& m, const IfacePiece& r, const IfaceRect& rc, uint32_t c, UiType t) {
	const int lw = l.valid() ? l.width : 0, rw = r.valid() ? r.width : 0;
	add(l, float(rc.l), float(rc.t), float(lw), float(rc.h()), c, t);
	add(m, float(rc.l + lw), float(rc.t), float(rc.w() - lw - rw), float(rc.h()), c, t);
	add(r, float(rc.r - rw), float(rc.t), float(rw), float(rc.h()), c, t);
}

void UiRenderer::vexpander(const IfacePiece& top, const IfacePiece& mid, const IfacePiece& bot, const IfaceRect& rc, uint32_t c,
                           UiType t) {
	const int th = top.valid() ? top.height : 0, bh = bot.valid() ? bot.height : 0;
	add(top, float(rc.l), float(rc.t), float(rc.w()), float(th), c, t);
	add(mid, float(rc.l), float(rc.t + th), float(rc.w()), float(rc.h() - th - bh), c, t);
	add(bot, float(rc.l), float(rc.b - bh), float(rc.w()), float(bh), c, t);
}

int UiRenderer::write_digits(const std::string& s, float x, float y, uint32_t c, int set) {
	float pen = x;
	for (char ch : s) {
		const int i = iface_digit_index(ch);
		if (i < 0) continue;
		const IfacePiece& p = itxt_->digit[set & 1][i];
		add(p, pen, y, 0, 0, c, UiType::Alpha);
		pen += float(p.width);
	}
	return int(pen - x);
}

int UiRenderer::digits_width(const std::string& s, int set) const {
	int w = 0;
	for (char ch : s) {
		const int i = iface_digit_index(ch);
		if (i >= 0) w += itxt_->digit[set & 1][i].width;
	}
	return w;
}

int UiRenderer::digits_height(int set) const { return itxt_->digit[set & 1][0].height; }

int UiRenderer::font(int size, int style) {
	const int i = fonts_xml_.pick(size, style);
	if (i < 0) return -1;
	if (!fonts_[size_t(i)]) {
		auto f = std::make_unique<UiFont>();
		if (!f->init(*files_, fonts_xml_.fonts[size_t(i)], scale_)) return -1;
		fonts_[size_t(i)] = std::move(f);
	}
	return i;
}

int UiRenderer::font_tag(const std::string& tag) {
	const int i = fonts_xml_.pick_tag(tag);
	if (i < 0) return -1;
	return font(fonts_xml_.fonts[size_t(i)].size, fonts_xml_.fonts[size_t(i)].bits);
}

int UiRenderer::font_file(const std::string& file, const std::string& family, int size) {
	const std::string key = file + "|" + std::to_string(size);
	auto it = file_fonts_.find(key);
	if (it != file_fonts_.end()) return it->second;
	FontEntry e;
	e.file = file, e.name = family, e.size = e.tex_size = size;
	auto f = std::make_unique<UiFont>();
	if (!files_ || !f->init(*files_, e, scale_)) return file_fonts_[key] = -1;
	fonts_.push_back(std::move(f));
	return file_fonts_[key] = int(fonts_.size()) - 1;
}

const FontMetrics* UiRenderer::font_metrics(int f) const {
	return f >= 0 && size_t(f) < fonts_.size() && fonts_[size_t(f)] ? &fonts_[size_t(f)]->metrics() : nullptr;
}

namespace {
// Splits markup into runs (slot, text) and icons (slot -1, text = the index).
template <class F>
void markup_runs(const std::string& s, F f) {
	int slot = 0;
	std::string run;
	auto flush = [&]() {
		if (!run.empty()) f(slot, run);
		run.clear();
	};
	for (size_t i = 0; i < s.size(); i++) {
		const char c = s[i];
		const bool dbl = i + 1 < s.size() && s[i + 1] == c;
		if ((c == '{' || c == '}' || c == '[' || c == ']') && dbl) {
			run += c;
			i++;
			continue;
		}
		if (c == '{') {
			flush();
			slot = 1;
			if (i + 2 < s.size() && s[i + 1] == '*' && s[i + 2] >= '0' && s[i + 2] <= '5') slot = s[i + 2] - '0', i += 2;
		} else if (c == '[') {
			flush();
			slot = 2;
		} else if (c == '}' || c == ']') {
			flush();
			slot = 0;
		} else if (c == '#' && s.compare(i, 5, "#ICON") == 0) {
			size_t j = i + 5;
			while (j < s.size() && s[j] >= '0' && s[j] <= '9') j++;
			if (j == i + 5) {
				run += c;
				continue;
			}
			flush();
			f(-1, s.substr(i + 5, j - i - 5));
			i = j - 1;
		} else {
			run += c;
		}
	}
	flush();
}
}  // namespace

int UiRenderer::markup_width(const Markup& m, const std::string& utf8) {
	int w = 0;
	markup_runs(utf8, [&](int slot, const std::string& t) {
		if (slot < 0) {
			const int n = std::atoi(t.c_str());
			if (m.icons && n >= 1 && size_t(n) <= m.icons->size()) w += (*m.icons)[size_t(n - 1)].width + 4;
		} else {
			w += text_width(m.font[slot], t);
		}
	});
	return w;
}

void UiRenderer::markup(const Markup& m, const std::string& utf8, float x, float y) {
	float pen = x;
	const FontMetrics* fm = font_metrics(m.font[0]);
	const int line_h = fm ? fm->font_height : 14;
	markup_runs(utf8, [&](int slot, const std::string& t) {
		if (slot < 0) {
			const int n = std::atoi(t.c_str());
			if (!m.icons || n < 1 || size_t(n) > m.icons->size()) return;
			const IfacePiece& p = (*m.icons)[size_t(n - 1)];
			add(p, pen, y + float(line_h - p.height) / 2, 0, 0, 0xFFFFFFFF, UiType::Alpha2);
			pen += float(p.width + 4);
			return;
		}
		text(m.font[slot], t, pen, y, m.color[slot], m.shadow);
		pen += float(text_width(m.font[slot], t));
	});
}

void UiRenderer::scroll(const XmlElement& rm, const IfaceRect& r, uint32_t tint) {
	IfacePiece p[9];
	for (int i = 0; i < 9; i++) p[i] = iface_find_piece(rm, "scroll", i);
	if (!p[0].valid()) {
		fill(float(r.l), float(r.t), float(r.w()), float(r.h()), (tint & 0x00FFFFFF) | 0xA0000000);
		return;
	}
	const int lw = p[0].width, rw = p[2].width, th = p[0].height, bh = p[6].height;
	const int mw = std::max(0, r.w() - lw - rw), mh = std::max(0, r.h() - th - bh);
	const int xs[3] = {r.l, r.l + lw, r.l + lw + mw}, ws[3] = {lw, mw, rw};
	const int ys[3] = {r.t, r.t + th, r.t + th + mh}, hs[3] = {th, mh, bh};
	for (int row = 0; row < 3; row++) {
		for (int col = 0; col < 3; col++) {
			if (ws[col] <= 0 || hs[row] <= 0) continue;
			add(p[row * 3 + col], float(xs[col]), float(ys[row]), float(ws[col]), float(hs[row]), tint, UiType::Alpha);
		}
	}
}

int UiRenderer::text_width(int f, const std::string& utf8) {
	if (f < 0 || size_t(f) >= fonts_.size() || !fonts_[size_t(f)]) return 0;
	int w = 0;
	for (char32_t cp : utf8_to_utf32(utf8)) w += fonts_[size_t(f)]->advance(cp);
	return w;
}

void UiRenderer::text(int f, const std::string& utf8, float x, float y, uint32_t c, uint32_t shadow, int sdx, int sdy) {
	if (f < 0 || size_t(f) >= fonts_.size() || !fonts_[size_t(f)]) return;
	UiFont& font = *fonts_[size_t(f)];
	const float s = font.scale();
	auto run = [&](float ox, float oy, uint32_t col) {
		float pen = ox;
		for (char32_t cp : utf8_to_utf32(utf8)) {
			const UiFont::Glyph& g = font.glyph(cp);
			if (g.page >= 0) {
				// The bitmap's 1-pixel margin column sits one scaled pixel left of the pen, so the ink starts at the pen.
				push_rect(&font.pages()[size_t(g.page)], float(g.x), float(g.y), float(g.w), float(g.h), pen - 1.0f / s,
				          oy + float(g.top_px) / s, float(g.w) / s, float(g.h) / s, col, UiType::Text, true);
			}
			pen += float(font.advance(cp));
		}
	};
	if (shadow >> 24) run(x + float(sdx), y + float(sdy), shadow);
	run(x, y, c);
}

void UiRenderer::text_scaled(int f, const std::string& utf8, float x, float y, float sc, uint32_t c, uint32_t shadow) {
	if (f < 0 || size_t(f) >= fonts_.size() || !fonts_[size_t(f)]) return;
	UiFont& font = *fonts_[size_t(f)];
	const float s = font.scale();
	auto run = [&](float ox, float oy, uint32_t col) {
		float pen = 0;
		for (char32_t cp : utf8_to_utf32(utf8)) {
			const UiFont::Glyph& g = font.glyph(cp);
			if (g.page >= 0) {
				const float gx = ox + (pen - 1.0f / s) * sc, gy = oy + float(g.top_px) / s * sc;
				const float xy[8] = {gx, gy, gx + float(g.w) / s * sc, gy, gx + float(g.w) / s * sc, gy + float(g.h) / s * sc, gx,
				                     gy + float(g.h) / s * sc};
				const float uv[8] = {float(g.x), float(g.y), float(g.x + g.w), float(g.y), float(g.x + g.w), float(g.y + g.h), float(g.x),
				                     float(g.y + g.h)};
				push(&font.pages()[size_t(g.page)], xy, uv, col, UiType::Text, false, true);
			}
			pen += float(font.advance(cp));
		}
	};
	if (shadow >> 24) run(x + sc, y + sc, shadow);
	run(x, y, c);
}

void UiRenderer::text_centered(int f, const std::string& utf8, const IfaceRect& r, uint32_t c, uint32_t shadow) {
	const FontMetrics* m = font_metrics(f);
	if (!m) return;
	const int w = text_width(f, utf8);
	text(f, utf8, float(r.l + (r.w() - w) / 2), float(r.t + (r.h() - m->font_height) / 2), c, shadow);
}

void UiRenderer::encode(int dw, int dh) {
	if (quads_.empty()) return;
	std::stable_sort(quads_.begin(), quads_.end(), [](const Quad& a, const Quad& b) {
		if (a.depth != b.depth) return a.depth < b.depth;
		if (a.text != b.text) return !a.text;
		return a.seq < b.seq;
	});
	std::vector<Vert> verts;
	verts.reserve(quads_.size() * 6);
	for (const Quad& q : quads_) {
		const int order[6] = {0, 1, 2, 0, 2, 3};
		for (int k : order) verts.push_back(q.v[k]);
	}
	std::vector<UiBatch> batches;
	size_t i = 0;
	while (i < quads_.size()) {
		size_t j = i + 1;
		while (j < quads_.size() && quads_[j].tex == quads_[i].tex && quads_[j].type == quads_[i].type && quads_[j].point == quads_[i].point) j++;
		const Quad& q = quads_[i];
		const TypeInfo ti = type_info(q.type);
		UiBatch bt;
		bt.first = i * 6, bt.count = (j - i) * 6;
		bt.tex = q.tex->tex ? q.tex : &white_;
		bt.pipe = ti.pipe, bt.mode = ti.mode, bt.test = ti.test, bt.ref = ti.ref, bt.point = q.point;
		batches.push_back(bt);
		i = j;
	}
	ui_backend_draw(backend_.get(), verts, batches, w_, h_, dw, dh);
	quads_.clear();
}

}  // namespace ron::gfx

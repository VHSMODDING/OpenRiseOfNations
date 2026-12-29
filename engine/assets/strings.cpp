#include "assets/strings.hpp"

#include <cstdlib>

#include "assets/xml.hpp"

namespace ron {

namespace {

// basic:str.obj primes[50] (0x00b14500)
const uint32_t kPrimes[50] = {127,   811,   1597,  2131,  2749,  4759,  5527,  5953,  8117,  9539,  10273, 10753, 11159,
                              12301, 13217, 14207, 15413, 17681, 18661, 19013, 21089, 22051, 25111, 25801, 27457, 28057,
                              29581, 30809, 32611, 34469, 36067, 37511, 38723, 40093, 41983, 43321, 45083, 47431, 49667,
                              50767, 53453, 55469, 57193, 59369, 61987, 65071, 73421, 77849, 84223, 89009};

// towlower for the characters the tables use (ASCII and Latin-1).
char16_t lower16(char16_t c) {
	if (c >= 'A' && c <= 'Z') return char16_t(c + 32);
	if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return char16_t(c + 32);
	return c;
}

void append_utf8(std::string& out, uint32_t cp) {
	if (cp < 0x80) {
		out += char(cp);
	} else if (cp < 0x800) {
		out += char(0xC0 | (cp >> 6));
		out += char(0x80 | (cp & 0x3F));
	} else if (cp < 0x10000) {
		out += char(0xE0 | (cp >> 12));
		out += char(0x80 | ((cp >> 6) & 0x3F));
		out += char(0x80 | (cp & 0x3F));
	} else {
		out += char(0xF0 | (cp >> 18));
		out += char(0x80 | ((cp >> 12) & 0x3F));
		out += char(0x80 | ((cp >> 6) & 0x3F));
		out += char(0x80 | (cp & 0x3F));
	}
}

// Numeric character references (&#N; / &#xH;); the XML reader decodes only the five named entities.
std::string decode_numeric(const std::string& s) {
	if (s.find("&#") == std::string::npos) return s;
	std::string out;
	for (size_t i = 0; i < s.size();) {
		if (s.compare(i, 2, "&#") == 0) {
			const size_t semi = s.find(';', i);
			if (semi != std::string::npos && semi - i < 12) {
				const bool hex = s[i + 2] == 'x' || s[i + 2] == 'X';
				const std::string num = s.substr(i + (hex ? 3 : 2), semi - i - (hex ? 3 : 2));
				append_utf8(out, uint32_t(std::strtoul(num.c_str(), nullptr, hex ? 16 : 10)));
				i = semi + 1;
				continue;
			}
		}
		out += s[i++];
	}
	return out;
}

std::string text_of(const XmlElement& e) { return decode_numeric(e.get("#text")); }

}  // namespace

const char* language_suffix(Language l) {
	switch (l) {
		case Language::German: return ".7";
		case Language::Spanish: return ".10";
		case Language::French: return ".12";
		case Language::Italian: return ".16";
		case Language::Chinese: return ".4";
		case Language::Japanese: return ".17";
		case Language::Korean: return ".18";
		default: return "";
	}
}

const char* language_code(Language l) {
	switch (l) {
		case Language::German: return "de";
		case Language::Spanish: return "es";
		case Language::French: return "fr";
		case Language::Italian: return "it";
		case Language::Chinese: return "zh";
		case Language::Japanese: return "ja";
		case Language::Korean: return "ko";
		default: return "en";
	}
}

const char* language_name(Language l) {
	switch (l) {
		case Language::German: return "Deutsch";
		case Language::Spanish: return "Espa\xC3\xB1ol";
		case Language::French: return "Fran\xC3\xA7" "ais";
		case Language::Italian: return "Italiano";
		case Language::Chinese: return "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87";
		case Language::Japanese: return "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E";
		case Language::Korean: return "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4";
		default: return "English";
	}
}

Language parse_language(const std::string& s) {
	const std::string l = to_lower(s);
	if (l == "de" || l == "german" || l == ".7") return Language::German;
	if (l == "es" || l == "spanish" || l == ".10") return Language::Spanish;
	if (l == "fr" || l == "french" || l == ".12") return Language::French;
	if (l == "it" || l == "italian" || l == ".16") return Language::Italian;
	if (l == "zh" || l == "chinese" || l == "tchinese" || l == ".4") return Language::Chinese;
	if (l == "ja" || l == "japanese" || l == ".17") return Language::Japanese;
	if (l == "ko" || l == "korean" || l == "koreana" || l == ".18") return Language::Korean;
	return Language::English;
}

std::vector<Language> available_languages(const GameFiles& files) {
	std::vector<Language> out{Language::English};
	for (Language l : {Language::German, Language::Spanish, Language::French, Language::Italian, Language::Chinese,
	                   Language::Japanese, Language::Korean}) {
		if (!files.resolve(std::string("Data/translated_strings.xml") + language_suffix(l)).empty()) out.push_back(l);
	}
	return out;
}

namespace {
Language g_language = Language::English;
}
Language current_language() { return g_language; }
void set_current_language(Language l) { g_language = l; }

// A text file as UTF-8: UTF-16 (LE / BE, with a BOM, as the Chinese files are) is converted, a UTF-8 BOM dropped.
std::string text_as_utf8(const std::string& raw) {
	const auto u = [&](size_t i) { return static_cast<unsigned char>(raw[i]); };
	if (raw.size() >= 3 && u(0) == 0xEF && u(1) == 0xBB && u(2) == 0xBF) return raw.substr(3);
	if (raw.size() < 2 || !((u(0) == 0xFF && u(1) == 0xFE) || (u(0) == 0xFE && u(1) == 0xFF))) return raw;
	const bool le = u(0) == 0xFF;
	std::string out;
	out.reserve(raw.size());
	for (size_t i = 2; i + 1 < raw.size(); i += 2) {
		uint32_t c = le ? (u(i) | (u(i + 1) << 8)) : ((u(i) << 8) | u(i + 1));
		if (c >= 0xD800 && c < 0xDC00 && i + 3 < raw.size()) {
			const uint32_t d = le ? (u(i + 2) | (u(i + 3) << 8)) : ((u(i + 2) << 8) | u(i + 3));
			if (d >= 0xDC00 && d < 0xE000) {
				c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
				i += 2;
			}
		}
		append_utf8(out, c);
	}
	// The XML declaration may still say encoding="UTF-16"; the reader ignores it.
	return out;
}

std::u32string utf8_to_utf32(const std::string& s) {
	std::u32string out;
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		uint32_t cp = c;
		int n = 0;
		if (c >= 0xF0) cp = c & 0x07, n = 3;
		else if (c >= 0xE0) cp = c & 0x0F, n = 2;
		else if (c >= 0xC0) cp = c & 0x1F, n = 1;
		i++;
		for (int k = 0; k < n && i < s.size(); k++, i++) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
		out += char32_t(cp);
	}
	return out;
}

std::u16string utf8_to_utf16(const std::string& s) {
	std::u16string out;
	for (char32_t cp : utf8_to_utf32(s)) {
		if (cp >= 0x10000) {
			cp -= 0x10000;
			out += char16_t(0xD800 + (cp >> 10));
			out += char16_t(0xDC00 + (cp & 0x3FF));
		} else {
			out += char16_t(cp);
		}
	}
	return out;
}

StringHash string_hash(const std::string& utf8) { return string_hash16(utf8_to_utf16(utf8)); }

StringHash string_hash16(const std::u16string& s) {
	uint32_t h = 0, hi = 0, n = uint32_t(s.size());
	for (size_t u = s.size(); u-- > 0;) {
		const uint32_t c = s[u], l = lower16(s[u]);
		h += kPrimes[u % 50] * c + kPrimes[c % 50] * n;
		hi += kPrimes[l % 50] * n + l * kPrimes[u % 50];
		n--;
	}
	return {h, hi};
}

std::string read_localised(const GameFiles& files, const std::string& name, Language lang) {
	const std::string loc = "Data/" + name + language_suffix(lang);
	if (!files.resolve(loc).empty()) return text_as_utf8(files.read_text(loc));
	return text_as_utf8(files.read_text("Data/" + name));
}

StringTables::StringTables(const GameFiles& files, Language lang) {
	{
		const XmlElement doc = parse_xml(read_localised(files, "internal_strings.xml", lang));
		for_each_element(doc, "STRING", [&](const XmlElement& e) { internal_.push_back(text_of(e)); });
	}
	{
		// Offsets refer to the base table. Some translations (zh, ja, ko) reorder, omit and add rows.
		// Match the stored keys, not hashes recomputed from the text, which may have been edited.
		const XmlElement doc = parse_xml(read_localised(files, "translated_strings.xml", lang));
		std::map<std::string, const XmlElement*> by_hash;
		if (lang != Language::English) {
			for_each_element(doc, "STRING", [&](const XmlElement& e) {
				if (e.has("hash")) by_hash.emplace(e.get("hash"), &e);
			});
		}
		if (!by_hash.empty() && !files.resolve("Data/translated_strings.xml").empty()) {
			const XmlElement base = parse_xml(read_localised(files, "translated_strings.xml", Language::English));
			for_each_element(base, "STRING", [&](const XmlElement& e) {
				const auto it = by_hash.find(e.get("hash"));
				translated_.push_back(decode_numeric((it == by_hash.end() ? e : *it->second).get("#raw")));
			});
		} else {
			// Preserve spaces used to join fragments (e.g. ", " and " ").
			for_each_element(doc, "STRING", [&](const XmlElement& e) { translated_.push_back(decode_numeric(e.get("#raw"))); });
		}
	}
	// Technology effects are stored separately from the interface lookup table.
	for (const std::string file : {"string_lookup.xml", "rules_string_lookup.xml"}) {
		const bool rules = file == "rules_string_lookup.xml";
		if (rules && files.resolve("Data/" + file).empty()) continue;
		const XmlElement doc = parse_xml(read_localised(files, file, lang));
		for_each_element(doc, "CAT", [&](const XmlElement& cat) {
			const auto key = uint32_t(std::strtoul(cat.get("hash").c_str(), nullptr, 10));
			if (rules && key != string_hash("BONUSDESC").hash) return;
			std::vector<Entry>& list = cats_[key];
			for (const XmlElement& s : cat.children) {
				if (s.name != "STRING") continue;
				list.push_back({uint32_t(std::strtoul(s.get("hash", "4294967295").c_str(), nullptr, 10)),
				                uint32_t(std::strtoul(s.get("hash_i", "4294967295").c_str(), nullptr, 10)), text_of(s)});
			}
		});
	}
	{
		const XmlElement doc = parse_xml(read_localised(files, "typenames.xml", lang));
		for_each_element(doc, "STRING", [&](const XmlElement& e) {
			if (e.has("hash")) typenames_[uint32_t(std::strtoul(e.get("hash").c_str(), nullptr, 10))] = text_of(e);
		});
	}
}

std::string StringTables::internal_at_offset(uint32_t offset) const {
	const size_t i = offset / 0x14;
	return offset % 0x14 == 0 && i < internal_.size() ? internal_[i] : std::string();
}

std::string StringTables::translated_at_offset(uint32_t offset) const {
	const size_t i = offset / 0x14;
	return offset % 0x14 == 0 && i < translated_.size() ? translated_[i] : std::string();
}

std::string StringTables::lookup(const std::string& text, const std::string& category) const {
	auto it = cats_.find(string_hash(category).hash);
	if (it == cats_.end()) return text;
	const StringHash h = string_hash(text);
	for (const Entry& e : it->second) {
		if (e.hash == h.hash) return e.text;
	}
	for (const Entry& e : it->second) {
		if (e.hash_i == h.hash_i) return e.text;
	}
	return text;
}

std::string StringTables::lookup_any(const std::string& text) const {
	if (text.empty()) return text;
	const StringHash h = string_hash(text);
	for (const char* c : {"WINTITLE", "MISC", "DROPBUTTON", "CATTITLES"}) {
		auto it = cats_.find(string_hash(c).hash);
		if (it == cats_.end()) continue;
		for (const Entry& e : it->second) {
			if (e.hash == h.hash) return e.text;
		}
	}
	for (const auto& [k, list] : cats_) {
		for (const Entry& e : list) {
			if (e.hash == h.hash) return e.text;
		}
	}
	return text;
}

std::string StringTables::type_name(const std::string& english) const {
	auto it = typenames_.find(string_hash(english).hash);
	return it == typenames_.end() ? std::string() : it->second;
}

std::map<uint32_t, std::string> StringTables::category_names() const {
	std::map<uint32_t, std::string> names;
	for (const std::string& s : internal_) names.emplace(string_hash(s).hash, s);
	return names;
}

}  // namespace ron

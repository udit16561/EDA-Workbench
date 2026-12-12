#pragma once
// Zip (miniz, MIT) and a minimal XML pull scanner, shared by the Excel (.xlsx) and Word (.docx)
// readers. Internal to eda_data.

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>

#include "core/Status.h"
#include "miniz.h"

namespace eda::data::zipxml {

namespace fs = std::filesystem;

inline std::string pathText(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// ---------------------------------------------------------------- zip

class Zip {
public:
    ~Zip() {
        if (open_) mz_zip_reader_end(&zip_);
    }
    Status open(const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return {ErrorCode::NotFound, "cannot open " + pathText(p)};
        data_.assign(std::istreambuf_iterator<char>(f), {});
        mz_zip_zero_struct(&zip_);
        if (!mz_zip_reader_init_mem(&zip_, data_.data(), data_.size(), 0))
            return {ErrorCode::InvalidArgument, pathText(p) + " is not a valid Office (zip) file"};
        open_ = true;
        return Status::ok();
    }
    bool has(const std::string& name) { return mz_zip_reader_locate_file(&zip_, name.c_str(), nullptr, 0) >= 0; }
    Result<std::string> read(const std::string& name) {
        const int idx = mz_zip_reader_locate_file(&zip_, name.c_str(), nullptr, 0);
        if (idx < 0) return Status{ErrorCode::InvalidArgument, "part missing in the file: " + name};
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&zip_, mz_uint(idx), &info)) return Status{ErrorCode::IoError, "cannot unpack " + name};
        // A small file can unpack to far more than the memory of the PC (a "zip bomb"). Real parts are text
        // that shrinks 5 to 50 times; a part of any size may shrink 250 times, and none may be over 1 GB.
        constexpr mz_uint64 kMaxPart = 1ull << 30, kSmall = 64ull << 20;
        if (info.m_uncomp_size > kMaxPart || (info.m_uncomp_size > kSmall && info.m_uncomp_size / 250 > info.m_comp_size))
            return Status{ErrorCode::InvalidArgument, name + " would unpack to " + std::to_string(info.m_uncomp_size >> 20) +
                                                          " MB, which is too large or not plausible for this file"};
        std::size_t n = 0;
        void* p = mz_zip_reader_extract_to_heap(&zip_, mz_uint(idx), &n, 0);
        if (!p) return Status{ErrorCode::IoError, "cannot unpack " + name};
        std::string out(static_cast<const char*>(p), n);
        mz_free(p);
        return out;
    }

private:
    std::string data_;
    mz_zip_archive zip_{};
    bool open_ = false;
};

// ---------------------------------------------------------------- minimal XML pull scanner

struct Tag {
    std::string name;  // local name (namespace prefix removed)
    std::map<std::string, std::string> attrs;  // local attribute names
    bool end = false, selfClosing = false;
};

inline std::string decodeEntities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        // The longest entity is &#x10FFFF; - searching the whole text for every '&' would take hours.
        const auto semi = std::string_view(s).substr(i, 12).find(';');
        if (semi == std::string_view::npos) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, semi - 1);
        std::uint32_t cp = 0;
        if (e == "amp") cp = '&';
        else if (e == "lt") cp = '<';
        else if (e == "gt") cp = '>';
        else if (e == "quot") cp = '"';
        else if (e == "apos") cp = '\'';
        else if (!e.empty() && e[0] == '#') cp = std::uint32_t(std::strtoul(e.c_str() + 1 + (e.size() > 1 && (e[1] == 'x' || e[1] == 'X')), nullptr, (e.size() > 1 && (e[1] == 'x' || e[1] == 'X')) ? 16 : 10));
        else { out += s[i]; continue; }
        if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;  // not a character
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        i += semi;
    }
    return out;
}

inline std::string localName(const std::string& n) {
    const auto c = n.find(':');
    return c == std::string::npos ? n : n.substr(c + 1);
}

class XmlScanner {
public:
    explicit XmlScanner(const std::string& s) : s_(s) {}
    // Next tag; `text` receives the (raw) character data before it.
    bool next(Tag& tag, std::string* text = nullptr) {
        for (;;) {
            const auto lt = s_.find('<', pos_);
            if (lt == std::string::npos) return false;
            if (text) text->assign(s_, pos_, lt - pos_);
            if (s_.compare(lt, 4, "<!--") == 0) { pos_ = s_.find("-->", lt); pos_ = pos_ == std::string::npos ? s_.size() : pos_ + 3; continue; }
            if (s_.compare(lt, 2, "<?") == 0 || s_.compare(lt, 2, "<!") == 0) { pos_ = s_.find('>', lt); pos_ = pos_ == std::string::npos ? s_.size() : pos_ + 1; continue; }
            const auto gt = s_.find('>', lt);
            if (gt == std::string::npos) return false;
            parse(lt + 1, gt, tag);
            pos_ = gt + 1;
            return true;
        }
    }

private:
    void parse(std::size_t b, std::size_t e, Tag& t) {
        t.attrs.clear();
        t.end = s_[b] == '/';
        if (t.end) ++b;
        t.selfClosing = e > b && s_[e - 1] == '/';
        if (t.selfClosing) --e;
        std::size_t i = b;
        while (i < e && !std::isspace(static_cast<unsigned char>(s_[i]))) ++i;
        t.name = localName(s_.substr(b, i - b));
        while (i < e) {
            while (i < e && std::isspace(static_cast<unsigned char>(s_[i]))) ++i;
            const std::size_t nb = i;
            while (i < e && s_[i] != '=' && !std::isspace(static_cast<unsigned char>(s_[i]))) ++i;
            const std::string name = localName(s_.substr(nb, i - nb));
            while (i < e && s_[i] != '"' && s_[i] != '\'') ++i;
            if (i >= e) break;
            const char q = s_[i++];
            const std::size_t vb = i;
            while (i < e && s_[i] != q) ++i;
            if (!name.empty()) t.attrs[name] = decodeEntities(s_.substr(vb, i - vb));
            ++i;
        }
    }
    const std::string& s_;
    std::size_t pos_ = 0;
};

}  // namespace eda::data::zipxml

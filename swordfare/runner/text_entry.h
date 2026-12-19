// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace swordfare::runner {

// SDL supplies committed UTF-8, while the stock field draws the full value.
// Byte offsets are kept at code-point boundaries for deletion and selection.
class TextEntry {
public:
    static constexpr std::size_t limit=1024;
    void open(std::string initial) {
        original_=std::move(initial);
        text_=original_;
        cursor_=anchor_=text_.size();
        active_=true;
    }
    void close() { active_=false; }
    bool active() const { return active_; }
    const std::string& text() const { return text_; }
    const std::string& original() const { return original_; }
    std::string selection() const {
        return text_.substr(std::min(cursor_,anchor_),selected_bytes());
    }
    void select_all() { anchor_=0;cursor_=text_.size(); }
    void move(int dir,bool selecting,bool to_end=false) {
        if (!selecting && cursor_!=anchor_ && !to_end)
            cursor_=dir<0 ? std::min(cursor_,anchor_) : std::max(cursor_,anchor_);
        else cursor_=to_end ? (dir<0 ? 0 : text_.size()) :
                              (dir<0 ? prev(cursor_) : next(cursor_));
        if (!selecting) anchor_=cursor_;
    }
    bool erase(bool backwards) {
        if (cursor_==anchor_)
            anchor_=backwards ? prev(cursor_) : next(cursor_);
        if (cursor_==anchor_) return false;
        return replace({});
    }
    bool replace(std::string_view value) {
        if (!valid(value) || value.size()>limit-(text_.size()-selected_bytes())) return false;
        const auto start=std::min(cursor_,anchor_);
        const auto count=selected_bytes();
        if (text_.compare(start,count,value)==0) {
            cursor_=anchor_=start+value.size();
            return false;
        }
        if (value.empty()) text_.erase(start,count);
        else text_.replace(start,count,value.data(),value.size());
        cursor_=anchor_=start+value.size();
        return true;
    }
    static bool valid(std::string_view s) {
        if (s.size()>limit) return false;
        for (std::size_t i=0;i<s.size();) {
            const auto c=static_cast<unsigned char>(s[i++]);
            if (c<32 || c==127) return false;
            if (c<128) continue;
            const unsigned n=c<0xc2 ? 0 : c<0xe0 ? 1 : c<0xf0 ? 2 : c<=0xf4 ? 3 : 0;
            if (!n || i+n>s.size()) return false;
            const auto first=static_cast<unsigned char>(s[i]);
            if ((c==0xe0 && first<0xa0) || (c==0xed && first>=0xa0) ||
                (c==0xf0 && first<0x90) || (c==0xf4 && first>=0x90)) return false;
            for (unsigned j=0;j<n;++j)
                if (!continuation(s[i++])) return false;
        }
        return true;
    }
private:
    static bool continuation(char c) { return (static_cast<unsigned char>(c)&0xc0)==0x80; }
    std::size_t prev(std::size_t p) const {
        if (!p) return 0;
        do { --p; } while (p && continuation(text_[p]));
        return p;
    }
    std::size_t next(std::size_t p) const {
        if (p==text_.size()) return p;
        do { ++p; } while (p<text_.size() && continuation(text_[p]));
        return p;
    }
    std::size_t selected_bytes() const {return std::max(cursor_,anchor_)-std::min(cursor_,anchor_);}
    std::string original_,text_;
    std::size_t cursor_=0,anchor_=0;
    bool active_=false;
};
}

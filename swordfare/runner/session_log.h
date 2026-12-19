// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <streambuf>
#include <string>
#include <string_view>

namespace swordfare::runner {

class SessionLog {
    static constexpr std::size_t line_limit=8192;
    static constexpr std::string_view level_for(std::string_view text, bool error) {
        if (text.find("failed")!=text.npos || text.find("ERROR:")!=text.npos ||
            text.substr(0,10)=="unresolved") return "E";
        if (text.find("Warning")!=text.npos || text.find("unavailable")!=text.npos ||
            text.find("restoring")!=text.npos) return "W";
        return error ? "W" : "I";
    }
    static constexpr std::string_view host_tag(std::string_view text) {
        if (text.substr(0,16)=="legacy_renderer=" || text.substr(0,14)=="legacy_canvas " ||
            text.substr(0,18)=="legacy_fullscreen=") return "Display";
        if (text.substr(0,5)=="kiwi_" || text.substr(0,4)=="sre_") return "Mods";
        if (text.substr(0,7)=="Native.") return "JNI";
        return "Swordfare";
    }

    class HostBuffer final : public std::streambuf {
        std::streambuf* original_;
        std::string line_;
        bool error_;
    public:
        HostBuffer(std::streambuf* original,bool error):original_(original),error_(error) {}
        ~HostBuffer() override { flush_line(); }
    protected:
        int_type overflow(int_type ch) override {
            if (traits_type::eq_int_type(ch,traits_type::eof())) return traits_type::not_eof(ch);
            const auto c=traits_type::to_char_type(ch);
            if (c=='\n') flush_line(true);
            else {
                line_+=c;
                if (line_.size()==line_limit) flush_line();
            }
            return ch;
        }
        int sync() override { return original_->pubsync(); }
    private:
        void flush_line(bool newline=false) {
            if (line_.empty()) return;
            // RCSP is a transport, not human output. Guest output never enters
            // this buffer, even when it contains text beginning with RCSP/1.
            if (!error_ && line_.rfind("RCSP/1 ",0)==0) {
                original_->sputn(line_.data(),static_cast<std::streamsize>(line_.size()));
                if (newline) original_->sputc('\n');
                original_->pubsync();
            } else emit(level_for(line_,error_),"Host",host_tag(line_),line_);
            line_.clear();
        }
    };

    std::streambuf* out_;
    std::streambuf* err_;
    HostBuffer stdout_, stderr_;
    bool enabled_;
public:
    explicit SessionLog(bool enabled):out_(std::cout.rdbuf()),err_(std::cerr.rdbuf()),
        stdout_(out_,false),stderr_(err_,true),enabled_(enabled) {
        if (enabled_) {std::cout.rdbuf(&stdout_); std::cerr.rdbuf(&stderr_);}
    }
    ~SessionLog() {
        if (enabled_) {std::cout.rdbuf(out_); std::cerr.rdbuf(err_);}
    }
    SessionLog(const SessionLog&)=delete;
    SessionLog& operator=(const SessionLog&)=delete;

    static bool emit(std::string_view severity,std::string_view source,
                     std::string_view category,std::string_view message) {
        const auto now=std::chrono::system_clock::now();
        const auto seconds=std::chrono::system_clock::to_time_t(now);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local,&seconds);
#else
        localtime_r(&seconds,&local);
#endif
        const auto millis=std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count()%1000;
        char time[24]{};
        std::strftime(time,sizeof time,"%H:%M:%S",&local);
        std::string clean;
        for (const auto c:message.substr(0,line_limit)) {
            const auto u=static_cast<unsigned char>(c);
            clean+=u<32 || u==127 ? ' ' : c;
        }
        std::string tag;
        for (const auto c:category.substr(0,128)) {
            const auto u=static_cast<unsigned char>(c);
            tag+=u<32 || u==127 || c=='[' || c==']' ? '_' : c;
        }
        const int written=std::fprintf(stderr,"%s.%03d [%.*s] [%.*s/%s] %s\n",
            time,static_cast<int>(millis),static_cast<int>(severity.size()),severity.data(),
            static_cast<int>(source.size()),source.data(),tag.c_str(),clean.c_str());
        return written>=0 && std::fflush(stderr)==0;
    }

    static bool guest_line(bool error,std::string_view text) {
        return emit(level_for(text,error),"Guest",error?"stderr":"stdio",text);
    }
    static std::string_view android_priority(unsigned p) {
        constexpr std::array<std::string_view,8> levels{"?","?","V","D","I","W","E","F"};
        return p<levels.size() ? levels[p] : "?";
    }
};

} // namespace swordfare::runner

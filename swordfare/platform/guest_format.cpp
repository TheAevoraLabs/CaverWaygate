#include "swordfare/platform/guest_format.h"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>

namespace swordfare::platform {
namespace {
using Guest = cpu::GuestMachine;
using Word = Guest::Address;

constexpr unsigned output_limit = 65536;
constexpr unsigned format_limit = 4096;
constexpr unsigned field_limit = 4096;
constexpr auto word_max = std::numeric_limits<Word>::max();

template<unsigned N>
bool get(const Guest& g, Word at, Word& result) {
    std::array<uint8_t, N> bytes{};
    if (at > word_max - (N - 1) || !g.read(at, bytes.data(), bytes.size())) return false;
    result = 0;
    for (unsigned i = 0; i < N; ++i) result |= Word(bytes[i]) << (8 * i);
    return true;
}

int text(const Guest& g, Word at, unsigned limit, bool require_nul, std::string& out) {
    for (unsigned i = 0; i < limit; ++i) {
        char c;
        if (at > word_max - i || !g.read(at + i, &c, 1)) return EFAULT;
        if (!c) return 0;
        out += c;
    }
    return require_nul ? EOVERFLOW : 0;
}

struct Args {
    const Guest& g;
    Word stack = 0, gr_top = 0, vr_top = 0;
    int32_t gr_off = 0, vr_off = 0;
    unsigned x = 0, v = 0;
    bool list = false;

    explicit Args(const Guest& guest) : g(guest), stack(guest.stack_pointer()) {}

    bool va(Word addr) {
        // AAPCS64 va_list: stack, GR save top, VR save top, two signed offsets.
        if (!addr || addr > word_max - 31 || addr % 8) return false;
        Word gr, vr;
        if (!get<8>(g, addr, stack) || !get<8>(g, addr+8, gr_top) ||
            !get<8>(g, addr+16, vr_top) || !get<4>(g, addr+24, gr) ||
            !get<4>(g, addr+28, vr)) return false;
        gr_off = static_cast<int32_t>(gr);
        vr_off = static_cast<int32_t>(vr);
        if (gr_off < -64 || vr_off < -128 || gr_off % 8 || vr_off % 16 ||
            (gr_off < 0 && gr_top % 8) || (vr_off < 0 && vr_top % 16)) return false;
        list = true;
        return true;
    }

    bool next(bool fp, Word& value) {
        if (!list) {
            if (fp && v < 8) { value = g.read_double_bits(v++); return true; }
            if (!fp && x < 8) { value = g.read_register(x++); return true; }
        } else {
            auto& off = fp ? vr_off : gr_off;
            if (off < 0) {
                const auto top = fp ? vr_top : gr_top;
                const Word distance = static_cast<Word>(-off);
                off += fp ? 16 : 8;
                return top >= distance && get<8>(g, top - distance, value);
            }
        }
        if (!stack || stack % 8 || stack > word_max - 8 || !get<8>(g, stack, value)) return false;
        stack += 8;
        return true;
    }
};

enum class Size { normal, hh, h, l, ll, j, z, t, large_l };
constexpr std::string_view int_conversions = "diuoxX";
constexpr std::string_view fp_conversions = "aAeEfFgG";

bool digit(char c) { return c >= '0' && c <= '9'; }
bool contains(std::string_view chars, char c) { return chars.find(c) != std::string_view::npos; }

// Host formats contain only parser-generated flags and validated numbers and
// one known typed conversion, never literal bytes from the guest format string.
template<typename T>
int format_one(std::string& out, std::string fmt, T value) {
    std::array<char, 2*field_limit+512> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), fmt.c_str(), value);
    if (n < 0) return EINVAL;
    if (static_cast<size_t>(n) >= buf.size() || out.size() + n > output_limit) return EOVERFLOW;
    out.append(buf.data(), static_cast<size_t>(n));
    return 0;
}

unsigned bits(Size l) {
    if (l == Size::hh) return 8;
    if (l == Size::h) return 16;
    if (l == Size::normal) return 32;
    return 64;
}

long long signed_value(Word raw, unsigned n) {
    if (n == 8) return static_cast<int8_t>(raw);
    if (n == 16) return static_cast<int16_t>(raw);
    if (n == 32) return static_cast<int32_t>(raw);
    return static_cast<int64_t>(raw);
}

int number(std::string_view source, size_t& at, int& result) {
    result = 0;
    while (at < source.size() && digit(source[at])) {
        result = result * 10 + (source[at++] - '0');
        if (result > int(field_limit)) return EOVERFLOW;
    }
    return 0;
}

int render(std::string_view fmt, Args& args, std::string& out) {
    for (size_t i = 0; i < fmt.size();) {
        const char literal = fmt[i++];
        if (literal != '%') {
            if (out.size() >= output_limit) return EOVERFLOW;
            out += literal;
            continue;
        }
        if (i == fmt.size()) return EINVAL;
        if (fmt[i] == '%') {
            if (out.size() >= output_limit) return EOVERFLOW;
            out += fmt[i++];
            continue;
        }

        constexpr std::string_view supported_flags = "-+ #0";
        std::string flags;
        while (i < fmt.size() && contains(supported_flags, fmt[i])) {
            if (!contains(flags, fmt[i])) flags += fmt[i];
            ++i;
        }
        int width = 0, precision = -1;
        Word raw;
        if (i < fmt.size() && fmt[i] == '*') {
            ++i;
            if (!args.next(false, raw)) return EFAULT;
            width = static_cast<int32_t>(raw);
            if (width < -int(field_limit) || width > int(field_limit)) return EOVERFLOW;
            if (width < 0) {
                width = -width;
                if (!contains(flags, '-')) flags += '-';
            }
        } else if (const int err = number(fmt, i, width)) return err;
        if (i < fmt.size() && fmt[i] == '.') {
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                ++i;
                if (!args.next(false, raw)) return EFAULT;
                precision = static_cast<int32_t>(raw);
                if (precision > int(field_limit)) return EOVERFLOW;
            } else if (const int err = number(fmt, i, precision)) return err;
        }
        Size len = Size::normal;
        if (i < fmt.size() && contains("hljztL", fmt[i])) {
            const char c = fmt[i++];
            if (c == 'h') { len = Size::h; if (i < fmt.size() && fmt[i] == 'h') { ++i; len = Size::hh; } }
            if (c == 'l') { len = Size::l; if (i < fmt.size() && fmt[i] == 'l') { ++i; len = Size::ll; } }
            if (c == 'j') len = Size::j;
            if (c == 'z') len = Size::z;
            if (c == 't') len = Size::t;
            if (c == 'L') len = Size::large_l;
        }
        if (i == fmt.size()) return EINVAL;
        const char c = fmt[i++];
        const bool integer = contains(int_conversions, c);
        const bool fp = contains(fp_conversions, c);
        const bool simple = contains("scp", c);
        if ((!integer && !fp && !simple) || (integer && len == Size::large_l) ||
            (fp && len != Size::normal && len != Size::l) || (simple && len != Size::normal) ||
            ((c == 'p' || c == 'c') && precision >= 0)) return EINVAL;
        if (!args.next(fp, raw)) return EFAULT;

        if (simple) {
            // String/byte/pointer padding is explicit. Pointer output is a
            // guest address, not a cast to a host pointer or host %p behavior.
            if (flags.find_first_not_of(c == 'p' ? "-0" : "-") != std::string::npos)
                return EINVAL;
            std::string value;
            if (c == 's') {
                if (!raw) {
                    value = "(null)";
                    if (precision >= 0 && size_t(precision) < value.size()) value.resize(precision);
                } else {
                    const int e = text(args.g, raw, precision < 0 ? output_limit + 1 : unsigned(precision),
                                       precision < 0, value);
                    if (e) return e;
                }
            } else if (c == 'p') {
                std::array<char, 19> p{};
                std::snprintf(p.data(), p.size(), "0x%llx", static_cast<unsigned long long>(raw));
                value = p.data();
            } else value += static_cast<char>(raw);
            const auto pad = size_t(width) > value.size() ? size_t(width) - value.size() : 0;
            if (out.size() + value.size() + pad > output_limit) return EOVERFLOW;
            if (contains(flags, '-')) { out += value; out.append(pad, ' '); }
            else if (c == 'p' && contains(flags, '0')) {
                out += "0x"; out.append(pad, '0'); out.append(value, 2, std::string::npos);
            } else { out.append(pad, ' '); out += value; }
            continue;
        }

        std::string control = "%" + flags;
        if (width) control += std::to_string(width);
        if (precision >= 0) control += "." + std::to_string(precision);
        int error;
        if (fp) {
            double value;
            static_assert(sizeof(value) == sizeof(raw));
            std::memcpy(&value, &raw, sizeof(value));
            error = format_one(out, control + c, value);
        } else if (c == 'd' || c == 'i') {
            if (contains(flags, '#')) return EINVAL;
            error = format_one(out, control + "ll" + c, signed_value(raw, bits(len)));
        } else {
            if (contains(flags, '+') || contains(flags, ' ') || (c == 'u' && contains(flags, '#'))) return EINVAL;
            const auto n = bits(len);
            const auto value = static_cast<unsigned long long>(n == 64 ? raw : raw & ((Word{1} << n) - 1));
            error = format_one(out, control + "ll" + c, value);
        }
        if (error) return error;
    }
    return 0;
}
bool put(Guest& g, Word ptr, Word value, unsigned count) {
    std::array<uint8_t,8> bytes{};
    for (unsigned i=0; i<count; ++i) bytes[i]=static_cast<uint8_t>(value >> (8*i));
    return ptr && ptr <= word_max-count && g.write(ptr, bytes.data(), count);
}

bool space(char c) { return contains(" \t\n\r\v\f", c); }

// Returns the number assigned (or EOF) via result. Failures in host/guest
// memory or unsupported conversions are errors rather than matching failures.
int scan(Guest& g, std::string_view format, const std::string& input, int& result) {
    Args args(g);
    args.x=2;
    std::size_t pos=0, fi=0;
    int assigned=0;
    bool completed=false;
    auto stop=[&](bool input_failure) {
        result = input_failure && !completed ? -1 : assigned;
        return 0;
    };
    while (fi<format.size()) {
        const char literal=format[fi++];
        if (space(literal)) {
            while (pos<input.size() && space(input[pos])) ++pos;
            continue;
        }
        if (literal!='%' || (fi<format.size() && format[fi]=='%')) {
            if (literal=='%') ++fi;
            if (pos==input.size() || input[pos]!=literal) return stop(pos==input.size());
            ++pos;
            continue;
        }
        const bool suppress=fi<format.size() && format[fi]=='*';
        if (suppress) ++fi;
        int width=0;
        const auto before=fi;
        if (const auto e=number(format,fi,width)) return e;
        if (fi!=before && !width) return EINVAL;
        Size len=Size::normal;
        if (fi<format.size()) {
            switch (format[fi]) {
                case 'h': ++fi; len=Size::h;
                    if (fi<format.size() && format[fi]=='h') { ++fi; len=Size::hh; } break;
                case 'l': ++fi; len=Size::l;
                    if (fi<format.size() && format[fi]=='l') { ++fi; len=Size::ll; } break;
                case 'j': ++fi; len=Size::j; break;
                case 'z': ++fi; len=Size::z; break;
                case 't': ++fi; len=Size::t; break;
                default: break;
            }
        }
        if (fi==format.size()) return EINVAL;
        const char conv=format[fi++];
        const bool numeric=contains("diuoxXp",conv), fp=contains(fp_conversions,conv);
        const bool str=conv=='s' || conv=='c' || conv=='[';
        if ((!numeric && !fp && !str && conv!='n') ||
            ((str || conv=='p') && len!=Size::normal) ||
            (fp && len!=Size::normal && len!=Size::l) ||
            (conv=='n' && (suppress || width))) return EINVAL;
        std::array<bool,256> selected{};
        if (conv=='[') {
            const bool inverse=fi<format.size() && format[fi]=='^';
            if (inverse) ++fi;
            if (fi<format.size() && format[fi]==']') { selected[']']=true; ++fi; }
            while (fi<format.size() && format[fi]!=']') {
                const unsigned first=static_cast<uint8_t>(format[fi++]);
                selected[first]=true;
                if (fi+1<format.size() && format[fi]=='-' && format[fi+1]!=']' &&
                    static_cast<uint8_t>(format[fi+1])>=first) {
                    ++fi;
                    const auto last=static_cast<uint8_t>(format[fi++]);
                    for (unsigned k=first;k<=last;++k) selected[k]=true;
                }
            }
            if (fi==format.size()) return EINVAL;
            ++fi;
            if (inverse) for (auto& b:selected) b=!b;
        }
        if (conv!='c' && conv!='[' && conv!='n')
            while (pos<input.size() && space(input[pos])) ++pos;
        if (pos==input.size() && conv!='n') return stop(true);
        std::size_t max=input.size()-pos;
        if (width && max>static_cast<unsigned>(width)) max=static_cast<unsigned>(width);
        if (conv=='c' && !width) max=1;
        std::size_t used=0;
        Word raw=0;
        unsigned bytes=bits(len)/8;
        if (str) {
            if (conv=='c') {
                if (width && max<static_cast<unsigned>(width)) return stop(true);
                used=max;
            } else {
                while (used<max && (conv=='s' ? !space(input[pos+used]) :
                           selected[static_cast<uint8_t>(input[pos+used])])) ++used;
            }
            if (!used) return stop(false);
        } else if (conv=='n') {
            raw=pos;
        } else {
            // Feed libc a bounded host-owned copy, never a guest pointer or format.
            const std::string token=input.substr(pos,max);
            char* end=nullptr;
            if (fp) {
                if (len==Size::l) {
                    const double f=std::strtod(token.c_str(),&end);
                    static_assert(sizeof(f)==sizeof(raw));
                    std::memcpy(&raw,&f,sizeof(f));
                    bytes=8;
                } else {
                    const float f=std::strtof(token.c_str(),&end);
                    uint32_t value;
                    std::memcpy(&value,&f,sizeof(value));
                    raw=value;
                    bytes=4;
                }
            } else {
                const int base=conv=='i' ? 0 : conv=='o' ? 8 : contains("xXp",conv) ? 16 : 10;
                raw=contains("di",conv) ? static_cast<Word>(std::strtoll(token.c_str(),&end,base)) :
                                          std::strtoull(token.c_str(),&end,base);
                if (conv=='p') bytes=8;
            }
            used=static_cast<std::size_t>(end-token.c_str());
            if (!used) return stop(false);
        }
        if (!suppress) {
            Word dst;
            if (!args.next(false,dst) || !dst) return EFAULT;
            if (str) {
                const std::string value=input.substr(pos,used);
                const auto count=used+(conv!='c');
                if (dst>word_max-count || !g.write(dst,value.c_str(),count)) return EFAULT;
            } else if (!put(g,dst,raw,bytes)) return EFAULT;
            if (conv!='n') ++assigned;
        }
        if (conv!='n') completed=true;
        pos+=used;
    }
    result=assigned;
    return 0;
}

void sanitize_log(std::string& value) {
    for (char& c:value) if (static_cast<unsigned char>(c)<32 || c==127) c=' ';
}
} // namespace

struct GuestFormat::LogState { std::string ident; unsigned facility=8; };

GuestFormat::GuestFormat(Guest& guest, Word errno_cell, Output output, Allocate allocate, TaggedLog tagged_log)
    : guest_(&guest), errno_cell_(errno_cell), output_(std::move(output)),
      allocate_(std::move(allocate)), tagged_log_(std::move(tagged_log)), log_(std::make_shared<LogState>()) {}

std::optional<Guest::Import> GuestFormat::dispatch(std::string_view name) const {
    const bool sized_checked = name == "__snprintf_chk" || name == "__vsnprintf_chk";
    const bool sized = name == "snprintf" || name == "vsnprintf" || sized_checked;
    const bool checked = name == "__sprintf_chk" || name == "__vsprintf_chk";
    const bool stream = name == "fprintf" || name == "vfprintf";
    const bool asprintf = name == "vasprintf";
    const bool scanning = name == "sscanf";
    const bool syslog = name == "syslog";
    const bool openlog = name == "openlog";
    const bool closelog = name == "closelog";
    const bool list = asprintf || name == "vsnprintf" || name == "vfprintf" ||
                      name == "__vsprintf_chk" || name == "__vsnprintf_chk" || name=="__android_log_vprint";
    const bool android_write = name=="__android_log_write";
    const bool android_buf = name=="__android_log_buf_write";
    const bool android_log = name=="__android_log_print" || name=="__android_log_vprint" ||
                             android_write || android_buf;
    const bool puts = name == "puts";
    if (!sized && !checked && !stream && !android_log && !scanning && !asprintf &&
        !syslog && !openlog && !closelog && !puts && name != "printf") return std::nullopt;
    return Guest::Import([owner=guest_, fallback_errno=errno_cell_, sink=output_, sized, sized_checked,
                          checked, stream, list, android_log, android_write, android_buf, asprintf, scanning, syslog,
                          openlog, closelog, puts, log=log_, tagged=tagged_log_, allocate=allocate_](Guest& g) {
        if (&g != owner) return false;
        auto fail = [&](int code) {
            const std::array<uint8_t, 4> bytes{{static_cast<uint8_t>(code), static_cast<uint8_t>(code >> 8), 0, 0}};
            return g.write(g.errno_address(fallback_errno), bytes.data(), bytes.size()) && g.write_register(0, Word(-1));
        };
        if (puts) {
            std::string value;
            if (const int error=text(g,g.read_register(0),output_limit+1,true,value)) return fail(error);
            value+='\n';
            if (!sink || !sink(0,value)) return fail(EIO);
            return g.write_register(0,0);
        }
        if (openlog || closelog) {
            std::string ident;
            if (openlog && g.read_register(0)) {
                if (text(g,g.read_register(0),128,true,ident)) return false;
                sanitize_log(ident);
            }
            log->ident=std::move(ident);
            const unsigned facility=openlog ? static_cast<unsigned>(g.read_register(2)) & 0x3f8 : 0;
            log->facility=facility ? facility : 8;
            return true; // Void; there is deliberately no syslog connection.
        }
        if (scanning) {
            std::string source, format;
            int result=0;
            if (const int error=text(g,g.read_register(0),output_limit+1,true,source)) return fail(error);
            if (const int error=text(g,g.read_register(1),format_limit,true,format)) return fail(error);
            if (const int error=scan(g,format,source,result)) return fail(error);
            return g.write_register(0,static_cast<Word>(result));
        }
        const Word out_ptr=g.read_register(0);
        if (asprintf && (!out_ptr || !put(g,out_ptr,0,8))) return fail(EFAULT);
        // Bionic ignores the fortify flag itself, but checks the compiler's
        // byte-size bound. A known overflow stops guest execution rather than
        // returning success or leaving behind a truncated string.
        const unsigned fmt_lane = android_buf ? 3 : sized_checked ? 4 : checked ? 3 : (sized || android_log) ? 2 : (stream || asprintf || syslog) ? 1 : 0;
        if (sized_checked && g.read_register(1) > g.read_register(3)) return false;
        std::string format, rendered;
        if (const int error = text(g, g.read_register(fmt_lane), (android_write || android_buf) ? output_limit+1 : format_limit, true, format)) return fail(error);
        Args args(g);
        args.x = fmt_lane + 1;
        if (list && !args.va(g.read_register(args.x))) return fail(EFAULT);
        if (android_write || android_buf) rendered=std::move(format);
        else if (const int error = render(format, args, rendered)) return fail(error);
        const auto rendered_size = rendered.size();
        if (asprintf) {
            if (!allocate) return fail(ENOSYS);
            const Word memory=allocate(rendered_size+1);
            if (!memory) return fail(ENOMEM);
            if (!g.write(memory,rendered.c_str(),rendered_size+1) || !put(g,out_ptr,memory,8))
                return fail(EFAULT);
        } else if (syslog) {
            sanitize_log(rendered);
            unsigned priority=static_cast<unsigned>(out_ptr) & 0x3ff;
            if (!(priority & 0x3f8)) priority |= log->facility;
            if (tagged) return tagged(false,priority,log->ident,rendered);
            return sink && sink(0,"[Syslog/"+std::to_string(priority)+"] "+
                                   (log->ident.empty() ? "" : log->ident+": ")+rendered+"\n");
        } else if (checked) {
            if (g.read_register(2) <= rendered_size ||
                !g.write(g.read_register(0), rendered.c_str(), rendered_size + 1)) return false;
        } else if (sized) {
            const auto capacity = g.read_register(1);
            if (capacity) {
                if (rendered.size() >= capacity) rendered.resize(static_cast<size_t>(capacity - 1));
                // Return the intended length even if the destination truncates.
                if (!g.write(g.read_register(0), rendered.c_str(), rendered.size() + 1)) return fail(EFAULT);
            }
        } else if (android_log) {
            std::string tag;
            if (const int error=text(g,g.read_register(android_buf?2:1),128,true,tag)) return fail(error);
            // Keep terminal control bytes from crossing the guest log bridge.
            auto clean=[](char c){return static_cast<unsigned char>(c)<32 || c==127 ? ' ' : c;};
            for (auto& c:tag) c=clean(c);
            for (auto& c:rendered) c=clean(c);
            if (tagged) {
                if (!tagged(true,static_cast<unsigned>(g.read_register(android_buf?1:0)),tag,rendered)) return fail(EIO);
            } else if (!sink || !sink(0,"[Android/"+tag+"] "+rendered+"\n")) return fail(EBADF);
        } else {
            if (!sink || (stream && !g.read_register(0)) ||
                !sink(stream ? g.read_register(0) : 0, rendered)) return fail(EBADF);
        }
        return g.write_register(0, rendered_size);
    });
}
} // namespace swordfare::platform

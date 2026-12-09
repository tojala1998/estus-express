#pragma once

#include <charconv>
#include <chrono>
#include <string>
#include <string_view>

namespace estus_express {

struct Settings {
    bool enabled = true;
    std::chrono::milliseconds hold_duration{500};  // HoldDurationMs, 150..2000
    int menu_function_key = 9;                     // MenuKey = F1..F12; 0 = empty value = menu disabled
    bool debug_keyboard_down = false;              // test aid: keyboard Down arrow counts as D-pad down
};

inline std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front()==' ' || s.front()=='\t' || s.front()=='\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back()==' ' || s.back()=='\t' || s.back()=='\r')) s.remove_suffix(1);
    return s;
}

inline bool parse_bool(std::string_view text,bool fallback) noexcept {
    if (text=="true" || text=="1") return true;
    if (text=="false" || text=="0") return false;
    return fallback;
}

inline Settings parse_settings(std::string_view text) noexcept {
    Settings result;
    while (!text.empty()) {
        const auto newline=text.find('\n');
        const auto line=trim(text.substr(0,newline));
        text=newline==std::string_view::npos ? std::string_view{} : text.substr(newline+1);
        if (line.empty() || line.front()==';' || line.front()=='#' || line.front()=='[') continue;
        const auto equals=line.find('=');
        if (equals==std::string_view::npos) continue;
        const auto key=trim(line.substr(0,equals));
        auto value=trim(line.substr(equals+1));
        const auto comment=value.find_first_of(";#");
        value=trim(value.substr(0,comment));
        if (key=="Enabled") result.enabled=parse_bool(value,result.enabled);
        else if (key=="MenuKey") {
            if (value.empty()) result.menu_function_key=0;  // empty = menu disabled
            else if (value.size()>=2 && (value.front()=='F' || value.front()=='f')) {
                int n=0;
                const auto parsed=std::from_chars(value.data()+1,value.data()+value.size(),n);
                if (parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && n>=1 && n<=12)
                    result.menu_function_key=n;
            }
        }
        else if (key=="DebugKeyboardDown") result.debug_keyboard_down=parse_bool(value,result.debug_keyboard_down);
        else if (key=="HoldDurationMs" && !value.empty()) {
            int milliseconds=0;
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),milliseconds);
            if (parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && milliseconds>=150 && milliseconds<=2000)
                result.hold_duration=std::chrono::milliseconds{milliseconds};
        }
    }
    return result;
}

// Returns `text` with `key=value` set: replaces the first uncommented line for the
// key (dropping any trailing remark) or appends one. Keeps the file's line endings.
inline std::string set_ini_value(std::string_view text,std::string_view key,std::string_view value) {
    const char* eol=text.find("\r\n")!=std::string_view::npos ? "\r\n" : "\n";
    std::string out;
    bool replaced=false;
    while (!text.empty()) {
        const auto newline=text.find('\n');
        auto raw=text.substr(0,newline);
        text=newline==std::string_view::npos ? std::string_view{} : text.substr(newline+1);
        const auto line=trim(raw);
        bool match=false;
        if (!replaced && !line.empty() && line.front()!=';' && line.front()!='#' && line.front()!='[') {
            const auto equals=line.find('=');
            match=equals!=std::string_view::npos && trim(line.substr(0,equals))==key;
        }
        if (match) { out.append(key); out+='='; out.append(value); replaced=true; }
        else { if (!raw.empty() && raw.back()=='\r') raw.remove_suffix(1); out.append(raw); }
        out+=eol;
    }
    if (!replaced) { out.append(key); out+='='; out.append(value); out+=eol; }
    return out;
}

} // namespace estus_express

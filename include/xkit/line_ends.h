#pragma once
// Files with the line ends of DOS and Windows ("\r\n"). An editor works on the text without
// the '\r's, and puts them back when it saves: what it types has the ends the file has.

#include <algorithm>
#include <string>

namespace fbx::xkit {

// Takes them off, if every line has one and there are no others; true if so. (A file with
// some of each is left as it is.)
inline bool takeDosEnds(std::string& text) {
    std::size_t ends = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] != '\n')) return false;
        if (text[i] != '\n') continue;
        if (i == 0 || text[i - 1] != '\r') return false;
        ++ends;
    }
    if (ends) std::erase(text, '\r');
    return ends != 0;
}

inline std::string withDosEnds(const std::string& text) {
    std::string out;
    out.reserve(text.size() + static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')));
    for (const char c : text) {
        if (c == '\n' && !out.ends_with('\r')) out += '\r';
        out += c;
    }
    return out;
}

}  // namespace fbx::xkit

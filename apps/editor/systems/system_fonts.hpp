#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace editor {
inline const std::vector<std::filesystem::path>& system_fonts() {
    namespace fs=std::filesystem;
    static const auto fonts=[] {
        std::vector<fs::path> roots;
#ifdef _WIN32
        if(auto p=std::getenv("WINDIR")) roots.emplace_back(fs::path(p)/"Fonts");
        if(auto p=std::getenv("LOCALAPPDATA")) roots.emplace_back(fs::path(p)/"Microsoft/Windows/Fonts");
#elif defined(__APPLE__)
        roots={"/Library/Fonts","/System/Library/Fonts"};
        if(auto p=std::getenv("HOME")) roots.emplace_back(fs::path(p)/"Library/Fonts");
#else
        roots={"/usr/share/fonts","/usr/local/share/fonts"};
        if(auto p=std::getenv("HOME")) {
            roots.emplace_back(fs::path(p)/".fonts");
            roots.emplace_back(fs::path(p)/".local/share/fonts");
        }
        if(auto p=std::getenv("XDG_DATA_HOME")) roots.emplace_back(fs::path(p)/"fonts");
#endif
        std::vector<fs::path> result;
        for(auto& root:roots) {
            std::error_code ec;
            for(fs::recursive_directory_iterator it(root,fs::directory_options::skip_permission_denied,ec),end;
                    it!=end && !ec; it.increment(ec)) {
                auto ext=it->path().extension().string();
                std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return char(std::tolower(c));});
                if((ext==".ttf" || ext==".otf") && it->is_regular_file(ec)) result.push_back(it->path());
            }
        }
        std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){
            return a.filename()==b.filename() ? a<b : a.filename()<b.filename();
        });
        result.erase(std::unique(result.begin(),result.end()),result.end());
        return result;
    }();
    return fonts;
}
}

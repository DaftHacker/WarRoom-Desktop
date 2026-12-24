#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <optional>

namespace desktop_update {
inline constexpr std::string_view kVersion="0.1.0";
inline constexpr std::uint32_t kMaxAsset=64u*1024u*1024u;
using Version=std::array<unsigned,3>;
inline std::optional<unsigned> Number(std::string_view s,unsigned max){
    if(s.empty()||s.size()>10||(s.size()>1&&s[0]=='0'))return {};
    unsigned n=0;
    for(char c:s){if(c<'0'||c>'9')return {};const unsigned digit=c-'0';
        if(digit>max||n>(max-digit)/10)return {};
        n=n*10+digit;
    }
    return n;
}
inline std::optional<Version> ParseVersion(std::string_view s){
    Version v{};
    for(unsigned i=0;i<3;++i){
        const auto p=s.find('.');
        if((i<2)!=(p!=std::string_view::npos))return {};
        const auto n=Number(s.substr(0,p),999999);if(!n)return {};v[i]=*n;
        if(i<2)s.remove_prefix(p+1);
    }
    return v;
}
inline bool HexDigest(std::string_view s){
    if(s.size()!=64)return false;
    for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
}
struct Release {std::string version,digest;unsigned bytes=0;};
inline std::optional<Release> ParseManifest(std::string_view s){
    if(s.size()>512)return {};
    auto line=[&]()->std::string_view{
        const auto p=s.find('\n');if(p==std::string_view::npos){auto r=s;s={};return r;}
        auto r=s.substr(0,p);s.remove_prefix(p+1);return r;
    };
    if(line()!="warroom-desktop-release-v1")return {};
    auto v=line(),d=line(),b=line();
    if(v.substr(0,8)!="version="||d.substr(0,7)!="sha256="||b.substr(0,6)!="bytes="||!s.empty())return {};
    v.remove_prefix(8);d.remove_prefix(7);b.remove_prefix(6);
    const auto size=Number(b,kMaxAsset);
    if(!ParseVersion(v)||!HexDigest(d)||!size||*size<1024)return {};
    return Release{std::string(v),std::string(d),*size};
}
inline bool IsNewer(const Release& candidate){
    auto a=ParseVersion(candidate.version),b=ParseVersion(kVersion);
    return a&&b&&*a>*b;
}
}

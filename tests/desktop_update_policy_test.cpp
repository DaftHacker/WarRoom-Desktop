#include "../WarRoomDesktop/src/DesktopUpdatePolicy.h"
#include <cassert>
using namespace desktop_update;
int main(){
    const std::string hash(64,'a');
    const auto v=[](std::string version){return "warroom-desktop-release-v1\nversion="+version+"\nsha256="+std::string(64,'a')+"\nbytes=4096\n";};
    auto r=ParseManifest(v("999999.0.0"));assert(r&&IsNewer(*r));
    assert(!ParseManifest(v("1.0.0")+"extra"));
    assert(!ParseVersion("1.0.0-rc"));assert(!ParseVersion("01.0.0"));
    assert(!ParseVersion("1.0"));assert(!ParseVersion("1.0.0.1"));
    assert(!ParseManifest("invalid"));
    assert(!IsNewer(Release{std::string(kVersion),hash,4096}));
    assert(!IsNewer(Release{"0.0.0",hash,4096}));
    assert(!Number("4294967296",kMaxAsset));
    assert(Number("0",0).value()==0);
    assert(!HexDigest(std::string(64,'g')));
    assert(!ParseManifest("warroom-desktop-release-v1\nversion=1.0.0\nsha256="+hash+"\nbytes=999999999\n"));
    assert(!ParseManifest("warroom-desktop-release-v1\nversion=../../evil\nsha256="+hash+"\nbytes=4096\n"));
    assert(!ParseManifest("warroom-desktop-release-v1\nversion=1.0.0\nsha256="+hash+"\nbytes=0\n"));
    assert(ParseVersion("1.10.0")>ParseVersion("1.2.99"));
}

// Everything that differs between the Switch and the PC preview build.
#pragma once
#include <string>
struct In { // edges, with auto-repeat on directions
    bool a = false, b = false, x = false, y = false, l = false, r = false, zl = false, zr = false, plus = false, minus = false;
    bool up = false, down = false, left = false, right = false, tap = false; float tx = 0, ty = 0; bool any() const { return a || b || x || y || l || r || zl || zr || plus || minus || up || down || left || right || tap; }
};
namespace platform {
bool init(std::string &err);
void shutdown();
bool running();                 // false once the system asks the app to close
void poll(In &);
bool limitedMemory();           // applet mode (opened from the Album)
std::string dataDir();
std::string assetDir();
void loadFonts();
bool keyboard(const std::string &title, const std::string &initial, bool password, std::string &out);
bool openWeb(const std::string &url, std::string &err);
void keepAwake(bool);
std::string scriptedShot();     // PC only: file name when a test script asks for a screenshot
}

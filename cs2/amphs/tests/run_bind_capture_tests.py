"""Exercise production bind polling without sending keyboard input to Windows."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parent.parent
out = root / 'build-clangcl' / 'bind-capture-tests'
out.mkdir(parents=True, exist_ok=True)
source = (root / 'project/external/xdraw/xui/xui.cpp').read_text(encoding='utf-8')
start = source.index('\t\tvoid process( const input_state& input )')
end = source.index('\n\t\tstd::span<setting* const> all(', start)
(out / 'bind_process.inc').write_text(source[start:end], encoding='utf-8')
fixture = r'''
#include <array>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <iostream>
#include <cstdlib>
using DWORD=unsigned long;
bool foreground=true;
std::array<bool,256> pressed{};
void* GetForegroundWindow(){return foreground?reinterpret_cast<void*>(1):nullptr;}
void GetWindowThreadProcessId(void*,DWORD* pid){*pid=42;}
DWORD GetCurrentProcessId(){return 42;}
short GetAsyncKeyState(int vk){return pressed.at(vk)?static_cast<short>(0x8000):0;}
namespace fixture {
constexpr std::uintptr_t null_id=0;
struct input_state{};
enum class bind_mode {toggle,hold_on,hold_off};
struct setting;
struct binding {int key{};bind_mode mode{};bool active{};setting* excludes{};};
struct setting {bool value{},armed{};binding bind;};
struct context {std::uintptr_t active_text_input{},active_keybind{};} ctx;
struct registry {std::vector<setting*> settings;std::unordered_map<int,bool> prev_key_state;
    std::uintptr_t listening_setting{};} reg;
context& get_ctx(){return ctx;}
registry& get_bind_registry(){return reg;}
#include "bind_process.inc"
}
void require(bool value,const char* message){if(!value){std::cerr<<message<<'\n';std::exit(1);}}
int main(){
    using namespace fixture;
    setting toggle{},hold{};toggle.bind.key=65;hold.bind.key=65;hold.bind.mode=bind_mode::hold_on;
    reg.settings={&toggle,&hold};
    ctx.active_keybind=123;pressed[65]=true;process({});
    require(!toggle.value&&!hold.value,"Assigning a held key activated a gameplay bind");
    // Closing the editor with that key still down must not manufacture a toggle edge.
    ctx.active_keybind=0;process({});require(!toggle.value,"Editor release manufactured a toggle press");
    pressed[65]=false;process({});require(!hold.value,"Released hold bind stayed active");
    pressed[65]=true;process({});require(toggle.value&&hold.value,"Normal bindings no longer activate");
    pressed[65]=false;process({});pressed[65]=true;ctx.active_text_input=44;process({});
    require(toggle.value&&!hold.value,"Text entry activated gameplay bindings");
    ctx.active_text_input=0;pressed[65]=false;process({});reg.listening_setting=8;pressed[65]=true;process({});
    require(toggle.value&&!hold.value,"Checkbox key capture activated gameplay bindings");
    reg.listening_setting=0;pressed[65]=false;process({});foreground=false;pressed[65]=true;process({});
    require(toggle.value&&!hold.value,"Unfocused window activated gameplay bindings");
    std::cout<<"PASS: actual bind polling suppresses held-key activation during both editors and text entry; normal edges and focus retained\n";
}
'''
(out / 'bind_capture_test.cpp').write_text(fixture, encoding='utf-8')
subprocess.run(['C:/Program Files/LLVM/bin/clang-cl.exe', '/nologo', '/std:c++20', '/EHsc', '/O2',
                'bind_capture_test.cpp', '/Fe:bind_capture_test.exe'], cwd=out, check=True)
subprocess.run([str(out / 'bind_capture_test.exe')], cwd=out, check=True)

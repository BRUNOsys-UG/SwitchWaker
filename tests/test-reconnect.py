from pathlib import Path
import os, subprocess, tempfile
root = Path(__file__).resolve().parents[1]
s = (root / 'SwitchWaker.ino').read_text()
a = s.index('static void armReconnect(')
b = s.index('static void noteHandshakeReady()', a)
code = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "wake_sequence.h"
constexpr int ESP_OK=0, portMAX_DELAY=0;
uint32_t t=0; uint32_t millis(){return t;}
void xSemaphoreTake(int,int){} void xSemaphoreGive(int){}
struct State { int mutex=0; bool connected=false,hid_started=true,acl_active=false,session_ready=false,reporting_enabled=false; uint8_t acl_peer[6]={}; } g_state;
WakeSequence g_wake;
bool g_host_valid=true,g_hid_ready=true,g_reconnect_armed=false,g_reconnect_manual=false;
uint8_t g_host[6]={1,2,3,4,5,6};
uint32_t g_reconnect_started=0,g_reconnect_log_at=0,g_reconnect_last_attempt=0,g_profile_poll_at=0;
unsigned g_reconnect_attempts=0;
bool reset=false; bool resetPending(){return reset;}
int dev=0; int *g_hid_dev=&dev; bool hid_connected=false; bool esp_hidd_dev_connected(int*){return hid_connected;}
struct esp_hidd_profile_status_t { bool hidd_inited=true; unsigned reg_app_num=1,conn_num=0; } profile;
int profile_result=0,connects=0; int esp_bt_hid_device_get_profile_status(esp_hidd_profile_status_t*p){*p=profile;return profile_result;}
int esp_bt_hid_device_connect(uint8_t*){++connects;return ESP_OK;}
const char *esp_err_to_name(int){return "status";}
struct Host { const char*c_str(){return "host";} }; Host hostText(uint8_t*){return {};}
struct Log { template<class... A>void printf(const char*,A...){} void println(const char*){} } Serial;
'''+s[a:b]+r'''
void advance(uint32_t n){t+=n;serviceReconnect();}
void seed(){g_state=State{};g_wake.phase=WakeSequence::Phase::Idle;profile=esp_hidd_profile_status_t{};profile_result=0;hid_connected=false;reset=false;connects=0;g_profile_poll_at=0;t+=100000;}
int main(){
 seed();armReconnect();advance(1499);assert(connects==0);advance(1);assert(connects==1);advance(7999);assert(connects==1);advance(250);assert(connects==2);
 seed();g_state.acl_active=true;memcpy(g_state.acl_peer,g_host,6);armReconnect();advance(2000);assert(connects==0);
 armReconnect(true);advance(1500);assert(connects==1);
 seed();g_state.acl_active=true;armReconnect(true);advance(2000);assert(connects==0);
 seed();profile.conn_num=1;armReconnect(true);advance(2000);assert(connects==0);profile.conn_num=0;advance(250);assert(connects==1);
 seed();hid_connected=true;armReconnect(true);advance(2000);assert(connects==0);
 seed();g_state.connected=true;g_state.session_ready=true;g_state.reporting_enabled=true;armReconnect(true);advance(2000);assert(!g_reconnect_armed&&connects==0);
 seed();reset=true;armReconnect(true);advance(2000);assert(connects==0);
 std::puts("PASS: actual reconnect scheduler with mocked APIs: cold-start grace, manual same-host ACL, foreign ACL, HID/profile busy, ready and reset guards");
}
'''
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/'test.cpp'; exe=Path(d)/'test'; cpp.write_text(code)
    subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pedantic','-I',str(root),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

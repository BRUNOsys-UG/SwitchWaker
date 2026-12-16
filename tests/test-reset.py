#!/usr/bin/env python3
"""Compile the actual reset/park functions against a deterministic fake ESP API."""
from pathlib import Path
import subprocess, tempfile, os
root=Path(__file__).resolve().parents[1]
s=(root/'SwitchWaker.ino').read_text()
def part(a,b):
    start=s.index(a)
    return s[start:s.index(b,start)]
code=r'''
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include <array>
#include "wake_sequence.h"
using esp_bd_addr_t=uint8_t[6];
using esp_err_t=int;
constexpr int ESP_OK=0, ESP_BT_STATUS_SUCCESS=0, ESP_BT_NON_CONNECTABLE=0, ESP_BT_NON_DISCOVERABLE=0, ESP_BT_CONNECTABLE=1, ESP_BT_GENERAL_DISCOVERABLE=1, portMAX_DELAY=0;
uint32_t clock_ms=0; uint32_t millis(){return clock_ms;}
void xSemaphoreTake(int,int){} void xSemaphoreGive(int){}
struct State { int mutex=0; bool connected=false, acl_active=false, parked=false, host_to_save=false, paired=false, hid_started=true, bond_remove_pending=false,bond_remove_done=false,bond_remove_ok=false; uint8_t pending_home_reports=0,bond_remove_peer[6]={}; } g_state;
bool g_hid_ready=true,g_boot_auto_pending=true,g_boot_check_pending=true,g_reconnect_armed=true,g_host_valid=true;
uint8_t g_host[6]={1,2,3,4,5,6}; uint32_t g_park_disconnect_at=0;
WakeSequence g_wake;
const char *kPrefsHostKey="host_bda", *kPrefsPairedKey="paired";
struct Prefs { std::map<std::string,int> data; bool isKey(const char*k){return data.count(k);} bool remove(const char*k){return data.erase(k)>0;} size_t putUChar(const char*k,uint8_t v){data[k]=v;return 1;} } g_prefs;
struct Server { std::string confirm="yes"; int status=0; std::string arg(const char*){return confirm;} void send(int c,const char*,const char*){status=c;} } g_server;
void redirectRoot(){g_server.status=303;}
struct Log { template<class... T> void printf(const char*,T...){} void println(const char*){} } Serial;
struct System { bool restarted=false; void restart(){restarted=true;} } ESP;
int hid=0; int *g_hid_dev=&hid; int scan=1, disconnects=0;
int esp_bt_gap_set_scan_mode(int c,int){scan=c;return ESP_OK;}
bool esp_hidd_dev_connected(int*){return g_state.connected;}
int esp_bt_hid_device_disconnect(){++disconnects;return ESP_OK;}
struct esp_hidd_profile_status_t { int conn_num=0; };
int esp_bt_hid_device_get_profile_status(esp_hidd_profile_status_t*p){p->conn_num=g_state.connected;return ESP_OK;}
std::vector<std::array<uint8_t,6>> bonds;
std::array<uint8_t,6> requested{}; int requests=0;
int esp_bt_gap_get_bond_device_num(){return static_cast<int>(bonds.size());}
int esp_bt_gap_get_bond_device_list(int*n,esp_bd_addr_t*p){*n=static_cast<int>(bonds.size());for(int i=0;i<*n;i++)memcpy(p[i],bonds[i].data(),6);return ESP_OK;}
int esp_bt_gap_remove_bond_device(uint8_t*p){++requests;memcpy(requested.data(),p,6);return ESP_OK;}
'''
code+=part('enum class ResetMode','static bool validHost(')
code+=part('static void resetFailed(', 'static void handleStatus()')
# Actual GAP completion branch, with fake callback wrapper.
code+=r'''
constexpr int ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT=1;
struct Param {struct {uint8_t bda[6];int status;} remove_bond_dev_cmpl;};
void completed(const std::array<uint8_t,6>& addr,int status) { Param p{}; memcpy(p.remove_bond_dev_cmpl.bda,addr.data(),6); p.remove_bond_dev_cmpl.status=status; Param*param=&p;int event=1;
'''
code+=part('  if (event == ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT)', ' else if (event == ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT')
code+='\n}\n'
code+=r'''
void advance(uint32_t ms){clock_ms+=ms;serviceReset();}
void seed(){g_prefs.data={{"host_bda",1},{"paired",1},{"base_mac",1},{"auto_wake",0},{"initial_home",0},{"unlock_count",1},{"initial_ms",900},{"hold_ms",100},{"gap_ms",500},{"unlock_ms",600},{"net_config",1},{"sb_initial",800},{"sb_home",1600},{"sb_menu",900},{"sb_final",800},{"sb_steps",2},{"sb_down",1}};bonds={{{1,2,3,4,5,6}},{{2,3,4,5,6,7}}};g_reset_mode=ResetMode::None;g_reset_stage=ResetStage::Idle;g_state=State{};g_host_valid=true;g_wake.phase=WakeSequence::Phase::Idle;ESP.restarted=false;g_server.confirm="yes";requests=0;g_hid_ready=true;}
void finishOne(){auto addr=requested;assert(bonds.front()==addr);bonds.erase(bonds.begin());completed(addr,ESP_BT_STATUS_SUCCESS);advance(1);}
int main(){
 seed();g_server.confirm="no";handleRepair();assert(g_server.status==400&&!resetPending());
 g_server.confirm="yes";g_state.connected=true;g_state.acl_active=true;handleRepair();assert(g_server.status==303&&g_state.parked&&scan==0&&g_prefs.data.at("reset_mode")==1&&disconnects==1&&!g_boot_auto_pending&&!g_reconnect_armed);
 advance(1500);assert(requests==0);g_state.connected=false;g_state.acl_active=false;advance(1);assert(requests==1&&g_reset_stage==ResetStage::AwaitRemove);
 completed({9,9,9,9,9,9},ESP_BT_STATUS_SUCCESS);advance(1);assert(requests==1);
 finishOne();assert(requests==2);finishOne();assert(g_reset_stage==ResetStage::Restart&&bonds.empty()&&!g_host_valid&&!g_prefs.isKey("host_bda")&&!g_prefs.isKey("paired")&&!g_prefs.isKey("reset_mode")&&g_prefs.isKey("base_mac")&&g_prefs.data.at("initial_ms")==900&&g_prefs.isKey("net_config")&&g_prefs.data.at("sb_steps")==2);
 advance(1000);assert(ESP.restarted);
 seed();handleFactoryReset();advance(1000);finishOne();finishOne();assert(g_prefs.data.size()==1&&g_prefs.isKey("base_mac"));advance(1000);assert(ESP.restarted);
 seed();handleRepair();advance(1000);advance(5000);assert(g_reset_stage==ResetStage::Failed&&g_prefs.isKey("host_bda")&&g_prefs.isKey("reset_mode")&&!ESP.restarted);handleRepair();assert(g_reset_stage==ResetStage::Close);
 seed();g_prefs.data["reset_mode"]=2;g_reset_mode=ResetMode::Factory;serviceReset();assert(g_reset_stage==ResetStage::Close&&g_state.parked&&!g_boot_auto_pending);advance(1000);completed(requested,1);advance(1);assert(g_reset_stage==ResetStage::Failed&&!ESP.restarted);
 seed();parkRadio();assert(g_state.parked&&!g_reconnect_armed);g_state.connected=true;int before=disconnects;clock_ms+=1000;serviceParked();assert(disconnects==before+1);assert(openRadio()&&!g_state.parked&&scan==1);
 std::puts("PASS: reset confirmation, disconnect wait, multiple bonds, matching callbacks, settings retention/defaults, failure/retry, resume and parked/reopen behavior");
}
'''
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/'reset.cpp'; exe=Path(d)/'reset'; cpp.write_text(code)
    subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pedantic','-I',str(root),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

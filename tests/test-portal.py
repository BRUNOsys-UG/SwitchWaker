#!/usr/bin/env python3
"""Compile the real portal renderer using host String/API doubles. Optionally run browser checks with --browser."""
from pathlib import Path
import subprocess, tempfile, os, sys
from html.parser import HTMLParser
root=Path(__file__).resolve().parents[1]
source=(root/'SwitchWaker.ino').read_text()
network=(root/'network_service.h').read_text()
def part(s,a,b):
    start=s.index(a); return s[start:s.index(b,start)]
code=r'''
#include <cassert>
#include <cstdint>
#include <string>
#include <cstdio>
#include <cstring>
#include "portal_ui.h"
#include "network_config.h"
#include "wake_sequence.h"
class String {
  std::string s;
public:
  String()=default; String(const char* x):s(x){} String(std::string x):s(std::move(x)){} String(uint32_t x):s(std::to_string(x)){}
  const char* c_str()const{return s.c_str();} void reserve(size_t n){s.reserve(n);}
  void replace(const char* a,const char*b){size_t p=0;while((p=s.find(a,p))!=std::string::npos){s.replace(p,std::strlen(a),b);p+=std::strlen(b);}}
  friend String operator+(const String&a,const String&b){return String(a.s+b.s);} String&operator+=(const String&b){s+=b.s;return *this;}
};
WakeConfig g_wake_config; StandbyConfig g_standby_config; bool g_auto_on=true;
NetworkConfig g_network; String g_topic="switchwaker/test";
struct Server{void sendHeader(const char*,const char*){}void send(int code,const char*,const String& body){assert(code==200);std::puts(body.c_str());}}g_server;
'''
code+=part(source,'static String numberField(', 'static void handleRoot()')
code+=part(network,'static String escapeHtml(', 'static String networkStatusJson()')
code+=part(network,'static String networkHtml()', 'template <size_t N>')
code+=part(source,'static void handleRoot()', 'static bool readSetting(')
code+=r'''
int main(){g_network.sta=1;g_network.mqtt=1;strcpy(g_network.ssid,"Test <&> Wi-Fi");strcpy(g_network.wifi_password,"secret-wifi");strcpy(g_network.mqtt_password,"secret-mqtt");strcpy(g_network.broker,"broker.local");handleRoot();}
'''
class Forms(HTMLParser):
    def __init__(self): super().__init__();self.forms=[];self.active=None;self.ids=[]
    def handle_starttag(self,tag,attrs):
        a=dict(attrs)
        if 'id' in a:self.ids.append(a['id'])
        if tag=='form':
            assert self.active is None;self.active=(a['action'],set());self.forms.append(self.active);assert a['method']=='post'
        if self.active and tag in ('input','select'):self.active[1].add(a['name'])
    def handle_endtag(self,tag):
        if tag=='form':assert self.active;self.active=None
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/'portal.cpp';exe=Path(d)/'portal';cpp.write_text(code)
    subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pedantic','-I',str(root),str(cpp),'-o',str(exe)],check=True)
    html=subprocess.check_output([str(exe)],text=True)
    parser=Forms();parser.feed(html);assert parser.active is None
    assert len(parser.ids)==len(set(parser.ids))
    forms=dict(parser.forms)
    assert set(forms)=={'/wake','/standby','/home','/reconnect','/disconnect','/cancel','/pair','/repair','/factory-reset','/settings','/standby-settings','/network'}
    assert '<button class="wake">Unlock</button>' in html
    assert '<summary>Unlock settings</summary>' in html and 'Automatic unlock on boot' in html
    assert 'Wake &amp; unlock' not in html and 'Wake settings' not in html
    assert html.index('HTTP and MQTT are unencrypted') < html.index("id='sta-fields'")
    assert 'Benedikt Hübschen (BRUNOsys)' in html and 'GPL-3.0' in html
    assert forms['/settings']=={'auto','initial','count','initial_ms','hold_ms','gap_ms','unlock_ms'}
    assert forms['/standby-settings']=={'sb_initial','sb_home','sb_menu','sb_steps','sb_direction','sb_final'}
    assert forms['/network']=={'mode','ssid','wifi_password','clear_wifi','hostname','mqtt','broker','port','username','mqtt_password','clear_mqtt','discovery'}
    assert 'secret-wifi' not in html and 'secret-mqtt' not in html and 'Test &lt;&amp;&gt; Wi-Fi' in html
    assert 'esp_reset_reason() == ESP_RST_SW && g_network_restart_cookie == kNetworkRestartCookie' in source
    assert 'g_network_restart_cookie = 0;' in source and '&& !network_restart &&' in source
    print('PASS: actual portal renderer, all 12 forms and field contracts, escaped SSID, password redaction, software-restart wake guard')
    if '--browser' in sys.argv:
        from playwright.sync_api import sync_playwright
        errors=[]
        with sync_playwright() as pw:
            browser=pw.chromium.launch(executable_path=os.environ.get('CHROMIUM','/usr/bin/chromium'),args=['--no-sandbox'])
            page=browser.new_page(viewport={'width':375,'height':812},is_mobile=True,has_touch=True)
            page.on('pageerror',lambda error:errors.append(str(error)))
            # No network access is required: emulate the device HTTP responses at fetch.
            page.evaluate("""() => {window.requests=[];window.fetch=async (url,options={})=>{const path=new URL(url,'http://switchwaker.local/').pathname;if(path==='/status')return new Response(JSON.stringify({connected:false,paired:true,reporting:false,wake:'Finished - Bluetooth disconnected',mode:'sta',ip:'192.168.1.50',mqttEnabled:true,mqttConnected:true,host:'00:11:22:33:44:55',bonds:1}));window.requests.push([path,[...options.body.entries()]]);if(path==='/standby')return new Response('Controller busy',{status:409});if(path==='/network')return new Response(JSON.stringify({restart:true,message:'Settings saved. Restarting.',url:'http://switchwaker.local/'}));return new Response('{}');}}""")
            page.set_content(html.replace('<head>','<head><base href="http://switchwaker.local/">',1));page.get_by_text('Switch paired',exact=True).wait_for(timeout=5000)
            assert page.evaluate('document.documentElement.scrollWidth <= innerWidth')
            page.get_by_role('button',name='Unlock').click();page.get_by_text('Unlock sequence requested.').wait_for();assert page.url=='about:blank'
            page.get_by_role('button',name='Standby',exact=True).click();page.get_by_text('Controller busy',exact=True).wait_for();assert page.locator('#notice').evaluate("el=>el.classList.contains('error')")
            page.get_by_text('Network & MQTT',exact=True).click();page.locator('[name=mode]').select_option('ap');assert not page.locator('#sta-fields').is_visible();page.locator('[name=mode]').select_option('sta');assert page.locator('#sta-fields').is_visible();page.locator('[name=mqtt]').uncheck();assert not page.locator('#mqtt-fields').is_visible();page.get_by_role('button',name='Save network settings').click();page.get_by_text('Settings saved. Restarting.',exact=False).wait_for();assert page.locator('#notice a').get_attribute('href')=='http://switchwaker.local/';sent=dict(page.evaluate('window.requests.at(-1)[1]'));assert sent['_ui']=='1' and sent['broker']=='broker.local'
            assert not errors,errors
            browser.close()
        print('PASS: Chromium mobile viewport, inline success/error, conditional fields, complete hidden-field submission, restart notification and link')

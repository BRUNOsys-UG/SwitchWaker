#pragma once
struct MdnsMock { bool active=false; bool begin(const char*){active=true;return true;} void end(){active=false;} bool addService(const char*,const char*,int){return true;} } MDNS;

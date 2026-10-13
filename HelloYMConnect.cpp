#ifndef BOOST_JSON_NO_LIB
#define BOOST_JSON_NO_LIB
#endif
#include <boost/json/src.hpp>
#include <curl/curl.h>
#include <regex>
#include <limits>
#ifdef __unix__
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#include "YMConnect.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <cmath>

namespace fs = std::filesystem;
using Steady = std::chrono::steady_clock;
static volatile std::sig_atomic_t g_running = 1;
static void stop(int) { g_running = 0; }
static std::mutex g_print;

struct Target { std::string code, ip; int dbId=0; };
struct Config {
  std::vector<Target> robots;
  std::string output="./data";
  int fastMs=1000, alarmMs=5000, operatingMs=60000, metadataMs=300000;
  int reconnectMs=5000;
  bool once=false, verbose=false;
  bool apiOnly=false, apiOnce=false, apiDryRun=false, allowHttp=false;
  std::string apiUrl, tokenFile;
  int apiIntervalMs=2000;
};
static std::string utcNow() {
  const auto now=std::chrono::system_clock::now();
  const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch())%1000;
  const std::time_t t=std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm,&t);
#else
  gmtime_r(&t,&tm);
#endif
  std::ostringstream os;
  os<<std::put_time(&tm,"%Y-%m-%dT%H:%M:%S")<<'.'<<std::setw(3)<<std::setfill('0')<<ms.count()<<'Z';
  return os.str();
}
static std::string quote(const std::string& s) {
  std::ostringstream os;os<<'"';
  for(unsigned char c:s) {
    switch(c){case '"':os<<"\\\"";break;case '\\':os<<"\\\\";break;
      case '\n':os<<"\\n";break;case '\r':os<<"\\r";break;
      case '\t':os<<"\\t";break;
      default:if(c<32){os<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<(int)c<<std::dec<<std::setfill(' ');}else os<<(char)c;
    }
  }
  os<<'"';return os.str();
}
static std::string sessionId() { // session+sequence identity, not a security token
  std::random_device rd;std::mt19937_64 eng(rd());
  auto n=[&](){return eng();};
  const uint64_t a=n(),b=n();
  std::ostringstream os;os<<std::hex<<std::setfill('0')<<std::setw(8)<<(uint32_t)(a>>32)
    <<'-'<<std::setw(4)<<(uint16_t)(a>>16)<<"-4"<<std::setw(3)<<((uint16_t)a&0xfff)
    <<"-a"<<std::setw(3)<<((uint16_t)(b>>52)&0xfff)<<'-'<<std::setw(12)<<(b&0xffffffffffffULL);
  return os.str();
}
static void log(const std::string& s){std::lock_guard<std::mutex> lock(g_print);std::cout<<utcNow()<<' '<<s<<std::endl;}
static int num(const std::string& s, int min,int max){
  size_t used=0;int n=std::stoi(s,&used);if(used!=s.size()||n<min||n>max)throw std::runtime_error("number outside range");return n;
}
static void usage(){
  std::cout << "\n One-file collector: polling + HTTP in this executable (no second program)\n";
  std::cout<<"RMS SLURBT C++ One-File Collector & HTTP API v3\n"
   <<"  --robot CODE@IP                 Repeatable, at least one (example DOJO@192.168.255.1)\n"
   <<"  --robot-db-id CODE=INTEGER      Optional mapping to Laravel robots.id\n"
   <<"  --output PATH                   JSONL destination (default ./data)\n"
   <<"  --poll-ms N                     Position/torque: 1000..60000 (default 1000)\n"
   <<"  --alarm-ms N                    Alarm snapshot: 1000..300000 (default 5000)\n"
   <<"  --operating-ms N                Operating time: 1000..3600000 (default 60000)\n"
   <<"  --metadata-ms N                 Extended probes: 5000..3600000 (default 300000)\n"
   <<"  --reconnect-ms N                Backoff 1000..60000 (default 5000)\n"
   <<"  --once                          One read cycle per controller, then exit\n"
   <<"  --verbose                       Print read summaries\n"
   <<"  --api-url URL                   Enable integrated C++ HTTP dispatch\n"
   <<"  --token-file FILE               Sanctum bearer token (chmod 600)\n"
   <<"  --allow-http                    Local development only\n"
   <<"  --api-interval-ms N             Queue scan every 500..60000 ms\n"
   <<"  --api-only                      Send existing queue, do not connect robot\n"
   <<"  --api-once                      One queue scan, exit (with --api-only)\n"
   <<"  --api-dry-run                   Validate queue without sending\n";
}
static Config parse(int argc,char** argv){
  Config c;
  std::map<std::string,int> idMappings;
  for(int i=1;i<argc;i++){
    std::string f=argv[i];if(f=="--help"||f=="-h"){usage();std::exit(0);}
    if(f=="--once"){c.once=true;continue;}if(f=="--verbose"){c.verbose=true;continue;}
    if(f=="--api-only"){c.apiOnly=true;continue;}
    if(f=="--api-once"){c.apiOnce=true;continue;}
    if(f=="--api-dry-run"){c.apiDryRun=true;continue;}
    if(f=="--allow-http"){c.allowHttp=true;continue;}
    if(i+1>=argc)throw std::runtime_error("missing value for "+f);
    std::string v=argv[++i];
    if(f=="--robot"){
      auto at=v.find('@');if(at==std::string::npos)throw std::runtime_error("robot must be CODE@IP");
      c.robots.push_back({v.substr(0,at),v.substr(at+1),0});
    }else if(f=="--robot-db-id"){
      auto at=v.find('=');if(at==std::string::npos)throw std::runtime_error("mapping must be CODE=ID");
      std::string code=v.substr(0,at);int id=num(v.substr(at+1),1,2147483647);
      idMappings[code]=id;
    }else if(f=="--output")c.output=v;
    else if(f=="--api-url")c.apiUrl=v;
    else if(f=="--token-file")c.tokenFile=v;
    else if(f=="--api-interval-ms")c.apiIntervalMs=num(v,500,60000);
    else if(f=="--poll-ms")c.fastMs=num(v,1000,60000);
    else if(f=="--alarm-ms")c.alarmMs=num(v,1000,300000);
    else if(f=="--operating-ms")c.operatingMs=num(v,1000,3600000);
    else if(f=="--metadata-ms")c.metadataMs=num(v,5000,3600000);
    else if(f=="--reconnect-ms")c.reconnectMs=num(v,1000,60000);
    else throw std::runtime_error("unknown argument "+f);
  }
  if(c.robots.empty() && !c.apiOnly)throw std::runtime_error("At least one --robot required");
  if(c.apiOnly && !c.robots.empty())throw std::runtime_error("--api-only does not take --robot");
  if(c.apiOnce && !c.apiOnly)throw std::runtime_error("--api-once requires --api-only");
  if(c.apiUrl.empty() && !c.apiDryRun && (c.apiOnly || !c.tokenFile.empty()))
    throw std::runtime_error("--api-url required to enable sending");
  for(auto &t:c.robots){
    if(idMappings.count(t.code))t.dbId=idMappings.at(t.code);
    if(t.code.empty()||t.ip.empty())throw std::runtime_error("Robot CODE and IP must be present");
    if(t.code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=std::string::npos)
      throw std::runtime_error("Robot CODE must contain only letters/numbers/_/-");
  }
  if(!c.apiUrl.empty() && !c.apiOnly && !c.apiDryRun &&
     std::any_of(c.robots.begin(),c.robots.end(),[](const Target&t){return t.dbId<=0;}))
    throw std::runtime_error("--api-url requires --robot-db-id CODE=ID for every robot");
  for(const auto&mapping:idMappings)if(std::none_of(c.robots.begin(),c.robots.end(),[&](const Target&t){return t.code==mapping.first;}))
    throw std::runtime_error("Database ID mapping for unknown robot "+mapping.first);
  for(size_t i=0;i<c.robots.size();i++)for(size_t j=0;j<i;j++)
    if(c.robots[i].code==c.robots[j].code)throw std::runtime_error("Duplicate robot CODE");
  return c;
}
static void waitMs(int ms){auto until=Steady::now()+std::chrono::milliseconds(ms);
  while(g_running&&Steady::now()<until)std::this_thread::sleep_for(std::chrono::milliseconds(50));}

struct Read {
  bool ok=false,attempted=false;int code=-1;std::string message="not_polled",at;
  void set(const StatusInfo&s){attempted=true;ok=s.StatusCode==0;code=s.StatusCode;
    std::ostringstream os;os<<s;message=os.str();at=utcNow();}
  void failure(const std::string&s){attempted=true;ok=false;code=-2;message=s;at=utcNow();}
  std::string json()const{
    return "{\"attempted\":"+std::string(attempted?"true":"false")+",\"ok\":"+(ok?"true":"false")+
      ",\"status_code\":"+std::to_string(code)+",\"message\":"+quote(message)+
      ",\"sampled_at_utc\":"+(at.empty()?"null":quote(at))+"}";
  }
};
static std::string axes(const std::optional<std::array<double,6>>&a,int prec){
  if(!a)return "null";static constexpr std::array<const char*,6> n={"S","L","U","R","B","T"};
  std::ostringstream os;os<<'{';for(size_t i=0;i<6;i++){
    if(i)os<<',';os<<quote(n[i])<<':';
    if(std::isfinite((*a)[i]))os<<std::fixed<<std::setprecision(prec)<<(*a)[i];else os<<"null";
  }return os.str()+'}';
}
class Writer {
  fs::path out;std::string robot,day;std::ofstream raw,api;
public:
  Writer(const std::string &dir,const std::string &name):out(dir),robot(name){fs::create_directories(out);}
  bool append(const std::string &record,const std::string &endpoint="",const std::string &payload=""){
    std::string today=utcNow().substr(0,10);
    if(today!=day){
      raw.close();api.close();day=today;
      raw.open(out/("rms_"+robot+"_"+day+".jsonl"),std::ios::app);
      api.open(out/("rms_"+robot+"_"+day+".api-queue.jsonl"),std::ios::app);
    }
    if(!raw||!api)return false;
    raw<<record<<'\n';raw.flush();if(!raw.good())return false;
    if(!endpoint.empty()){
      api<<"{\"endpoint\":"<<quote(endpoint)<<",\"payload\":"<<payload<<"}\n";api.flush();
      if(!api.good())return false;
    }
    return true;
  }
};
static std::string envelope(const Target&t,const std::string&session,const std::string&type,const std::string&ts,const std::string&body){
 return "{\"schema_version\":2,\"source\":\"YMConnect\",\"robot_code\":"+quote(t.code)+
   ",\"ip\":"+quote(t.ip)+",\"session_id\":"+quote(session)+",\"type\":"+quote(type)+
   ",\"timestamp_utc\":"+quote(ts)+",\"data\":"+body+"}";
}
static std::string apiBase(const Target&t){return "\"robot_id\":"+std::to_string(t.dbId)+",";}
static void appendOrThrow(Writer&w,const std::string&r,const std::string&endpoint="",const std::string&payload=""){
 if(!w.append(r,endpoint,payload))throw std::runtime_error("failed to append JSONL to disk");
}

// SDK-dependent read-only probe: only calls an interface if the installed
// header declares an UNAMBIGUOUS method taking exactly one output object.
// Methods requiring parameters are left disabled until reviewed against that SDK.
struct Probe {Read status;bool serializable=false;std::string data="null",availability="unsupported_signature_or_sdk";};
template<class T,class=void>struct has_ostream:std::false_type{};
template<class T>struct has_ostream<T,std::void_t<decltype(std::declval<std::ostream&>()<<std::declval<const T&>())>>:std::true_type{};
template<class C,class T>
Probe callOneOut(C* p,StatusInfo(C::*method)(T&)){
  Probe r;T data{};
  try{auto st=(p->*method)(data);r.status.set(st);r.availability=st.StatusCode==0?"read_success":"sdk_error";
    if(r.status.ok){if constexpr(has_ostream<T>::value){std::ostringstream os;os<<data;r.data=quote(os.str());r.serializable=true;}
      else r.availability="read_ok_but_payload_not_serializable";}
  }catch(const std::exception&e){r.status.failure(e.what());r.availability="exception";}
  catch(...){r.status.failure("unknown SDK exception");r.availability="exception";}
  return r;
}
template<class C,class T>
Probe callOneOut(C* p,StatusInfo(C::*method)(T&) const){
  Probe r;T data{};try{auto st=(p->*method)(data);r.status.set(st);r.availability=r.status.ok?"read_success":"sdk_error";
  if(r.status.ok){if constexpr(has_ostream<T>::value){std::ostringstream os;os<<data;r.data=quote(os.str());r.serializable=true;}
      else r.availability="read_ok_but_payload_not_serializable";}}
  catch(const std::exception&e){r.status.failure(e.what());r.availability="exception";}
  return r;
}
template<class C,class Method>
Probe callOneOut(C*,Method){return Probe{};} // unsupported output signature
#define HAS_METHOD(name) template<class C,class=void>struct has_##name:std::false_type{}; \
 template<class C>struct has_##name<C,std::void_t<decltype(&C::name)>>:std::true_type{};
HAS_METHOD(ReadState)
HAS_METHOD(GetExecutingJobInformation)
HAS_METHOD(GetAlarmHistory)
HAS_METHOD(ReadSystemInformation)
#undef HAS_METHOD
#define PROBE_METHOD(fn) template<class C>Probe probe_##fn(C* p){ \
 if constexpr(has_##fn<C>::value) return callOneOut(p,&C::fn); else return Probe{}; }
PROBE_METHOD(ReadState)
PROBE_METHOD(GetExecutingJobInformation)
PROBE_METHOD(GetAlarmHistory)
PROBE_METHOD(ReadSystemInformation)
#undef PROBE_METHOD
// Axis read may be absent in older SDK; do not make it a build blocker.
template<class C,class=void>struct has_axis_configuration:std::false_type{};
template<class C>struct has_axis_configuration<C,std::void_t<decltype(
 std::declval<C&>().ReadAxisConfiguration(ControlGroupId::R1,std::declval<std::array<char,8>&>()))>>:std::true_type{};
template<class C>std::pair<Read,std::string> axisConfiguration(C* cg){
 Read result;std::string payload="null";
 if constexpr(has_axis_configuration<C>::value){
   try{std::array<char,8> conf{};auto st=cg->ReadAxisConfiguration(ControlGroupId::R1,conf);result.set(st);
     if(result.ok){std::ostringstream os;os<<'[';for(size_t i=0;i<conf.size();i++){
       if(i)os<<',';os<<(int)(unsigned char)conf[i];}os<<']';payload=os.str();}}
   catch(const std::exception&e){result.failure(e.what());}catch(...){result.failure("unknown axis configuration exception");}
 }
 return {result,payload};
}
// Optional members differ across YMConnect SDK versions.
template<class C,class=void>struct has_job:std::false_type{};
template<class C>struct has_job<C,std::void_t<decltype(std::declval<C>().Job)>>:std::true_type{};
template<class C,class=void>struct has_info:std::false_type{};
template<class C>struct has_info<C,std::void_t<decltype(std::declval<C>().Status)>>:std::true_type{};
template<class C,class=void>struct has_faults:std::false_type{};
template<class C>struct has_faults<C,std::void_t<decltype(std::declval<C>().Faults)>>:std::true_type{};
template<class C>Probe state(C*p){if constexpr(has_info<C>::value)return probe_ReadState(p->Status);else return Probe{};}
template<class C>Probe job(C*p){if constexpr(has_job<C>::value)return probe_GetExecutingJobInformation(p->Job);else return Probe{};}
template<class C>Probe sysinfo(C*p){if constexpr(has_info<C>::value)return probe_ReadSystemInformation(p->Status);else return Probe{};}
template<class C>Probe history(C*p){if constexpr(has_faults<C>::value)return probe_GetAlarmHistory(p->Faults);else return Probe{};}
static std::string probeJson(const Probe&p){return "{\"availability\":"+quote(p.availability)+
    ",\"status\":"+p.status.json()+",\"payload_decoded\":"+(p.serializable?"true":"false")+
    ",\"sdk_text\":"+p.data+"}";}

static bool coreFast(MotomanController*robot, const Target&t,const std::string&session,Writer&w,uint64_t seq,long long up,bool verbose){
  Read p,tor;std::optional<std::array<double,6>> pos,torques;
  try{PositionData d{};auto st=robot->ControlGroup->ReadPositionData(ControlGroupId::R1,CoordinateType::Pulse,0,0,d);
    p.set(st);if(p.ok){std::array<double,6> a{};for(size_t i=0;i<6;i++)a[i]=static_cast<double>(d.axisData[i]);pos=a;}}
  catch(const std::exception&e){p.failure(e.what());}catch(...){p.failure("unknown position exception");}
  try{TorqueData d{};auto st=robot->ControlGroup->ReadTorqueData(ControlGroupId::R1,d);
    tor.set(st);if(tor.ok){std::array<double,6>a{};for(size_t i=0;i<6;i++)a[i]=static_cast<double>(d.axisData[i]);torques=a;}}
  catch(const std::exception&e){tor.failure(e.what());}catch(...){tor.failure("unknown torque exception");}
  const std::string ts=utcNow(),pa=axes(pos,0),ta=axes(torques,4);
  const std::string body="{\"sequence\":"+std::to_string(seq)+",\"collector_uptime_seconds\":"+std::to_string(up)+
      ",\"position\":{\"status\":"+p.json()+",\"unit\":\"pulse\",\"axes\":"+pa+
      "},\"torque\":{\"status\":"+tor.json()+",\"unit\":\"sdk_raw\",\"axes\":"+ta+"}}";
  std::string endpoint,payload;
  if(t.dbId>0){endpoint="/api/v1/collector/telemetry";
    payload="{"+apiBase(t)+"\"collector_session_id\":"+quote(session)+",\"sequence\":"+std::to_string(seq)+
      ",\"collector_uptime_seconds\":"+std::to_string(up)+",\"sampled_at\":"+quote(ts)+
      ",\"position_ok\":"+(p.ok?"true":"false")+",\"position_status_code\":"+std::to_string(p.code)+
      ",\"position_status_message\":"+quote(p.message)+",\"position_sampled_at\":"+(p.at.empty()?"null":quote(p.at))+
      ",\"position_pulses\":"+pa+",\"torque_ok\":"+(tor.ok?"true":"false")+
      ",\"torque_status_code\":"+std::to_string(tor.code)+",\"torque_status_message\":"+quote(tor.message)+
      ",\"torque_sampled_at\":"+(tor.at.empty()?"null":quote(tor.at))+
      ",\"torque_unit\":\"sdk_raw\",\"torque_axes\":"+ta+"}";
  }
  appendOrThrow(w,envelope(t,session,"telemetry",ts,body),endpoint,payload);
  if(verbose){
    std::ostringstream os;os<<"["<<t.code<<"] pos="<<(p.ok?"OK":"FAIL")
      <<" torque="<<(tor.ok?"OK":"FAIL");
    constexpr std::array<const char*,6> labels={"S","L","U","R","B","T"};
    if(pos){os<<" PULSE[";for(size_t i=0;i<6;i++){if(i)os<<' ';os<<labels[i]<<'='<<std::fixed<<std::setprecision(0)<<(*pos)[i];}os<<']';}
    if(torques){os<<" TORQUE_RAW[";for(size_t i=0;i<6;i++){if(i)os<<' ';os<<labels[i]<<'='<<std::fixed<<std::setprecision(2)<<(*torques)[i];}os<<']';}
    log(os.str());
  }
  return p.ok||tor.ok;
}
static void coreAlarm(MotomanController*robot,const Target&t,const std::string&session,Writer&w){
  Read r;std::optional<std::string>sdk;
  try{ActiveAlarms d{};auto st=robot->Faults->GetActiveAlarms(d);r.set(st);
    if(r.ok){std::ostringstream os;os<<d;sdk=os.str();}}
  catch(const std::exception&e){r.failure(e.what());}catch(...){r.failure("unknown alarms exception");}
  std::string ts=utcNow(),raw=sdk?quote(*sdk):"null";
  std::string body="{\"status\":"+r.json()+",\"sdk_text\":"+raw+
    ",\"active_alarm_count\":null,\"parsed_alarms\":null}";
  std::string endpoint,payload;
  if(t.dbId>0){endpoint="/api/v1/collector/alarms/snapshots";
    payload="{"+apiBase(t)+"\"sampled_at\":"+quote(ts)+",\"read_ok\":"+(r.ok?"true":"false")+
      ",\"status_code\":"+std::to_string(r.code)+",\"status_message\":"+quote(r.message)+
      ",\"sdk_text\":"+raw+",\"active_alarm_count\":null}";}
  appendOrThrow(w,envelope(t,session,"alarm_snapshot",ts,body),endpoint,payload);
}
static void coreOperating(MotomanController*robot,const Target&t,const std::string&session,Writer&w){
  Read r;std::optional<std::string>raw;
  try{TimeData d{};auto st=robot->Status->ReadOperatingTimes(ControlGroupId::R1,TimeType::ServoPowerOnTimeRobot,d);
    r.set(st);if(r.ok){std::ostringstream os;os<<d.elapsedTime;raw=os.str();}}
  catch(const std::exception&e){r.failure(e.what());}catch(...){r.failure("unknown operating-time exception");}
  std::string ts=utcNow(),v=raw?quote(*raw):"null";
  std::string body="{\"time_type\":\"ServoPowerOnTimeRobot\",\"status\":"+r.json()+
    ",\"sdk_raw\":"+v+",\"unit_validation\":\"pending\"}";
  std::string endpoint,payload;
  if(t.dbId>0){endpoint="/api/v1/collector/operating-times";
    payload="{"+apiBase(t)+"\"time_type\":\"ServoPowerOnTimeRobot\",\"sampled_at\":"+quote(ts)+
    ",\"read_ok\":"+(r.ok?"true":"false")+",\"status_code\":"+std::to_string(r.code)+
    ",\"status_message\":"+quote(r.message)+",\"value_raw\":"+v+",\"value_seconds\":null}";}
  appendOrThrow(w,envelope(t,session,"operating_time",ts,body),endpoint,payload);
}
static void conn(Writer&w,const Target&t,const std::string&session,const std::string&st,const std::string&msg){
  auto ts=utcNow();std::string body="{\"state\":"+quote(st)+",\"message\":"+quote(msg)+"}";
  std::string endpoint,payload;
  if(t.dbId>0){endpoint="/api/v1/collector/connections";
    payload="{"+apiBase(t)+"\"state\":"+quote(st)+",\"message\":"+quote(msg)+
      ",\"ip_address\":"+quote(t.ip)+",\"occurred_at\":"+quote(ts)+"}";}
  appendOrThrow(w,envelope(t,session,"connection",ts,body),endpoint,payload);
}
static void extended(MotomanController*robot,const Target&t,const std::string&session,Writer&w){
  // Data-rich outputs and polling signatures vary by SDK. We never fake their state.
  struct Entry{const char*type;Probe probe;};
  std::vector<Entry> entries={{"controller_state",state(robot)},
    {"executing_job",job(robot)}, {"alarm_history",history(robot)},
    {"system_information",sysinfo(robot)}};
  for(const auto&e:entries){auto ts=utcNow();appendOrThrow(w,envelope(t,session,e.type,ts,probeJson(e.probe)));}
  auto [axisRead,values]=axisConfiguration(robot->ControlGroup);
  auto ts=utcNow();appendOrThrow(w,envelope(t,session,"axis_configuration",ts,
    "{\"status\":"+axisRead.json()+",\"axis_configuration_codes\":"+values+"}"));
}
static void worker(Config cfg,Target t){
  try{
    const std::string session=sessionId();Writer w(cfg.output,t.code);
    const auto processStarted=Steady::now();uint64_t sequence=0;
    log("["+t.code+"] start ip="+t.ip+" session="+session+(t.dbId?" API queue ON":" API queue OFF"));
    while(g_running){
      StatusInfo cs{};MotomanController* r=nullptr;
      try{r=YMConnect::OpenConnection(t.ip.c_str(),cs);}catch(const std::exception&e){log("["+t.code+"] OpenConnection exception: "+e.what());}
      if(!r||cs.StatusCode!=0){
        std::ostringstream os;os<<cs;if(r)YMConnect::CloseConnection(r);
        conn(w,t,session,"offline",os.str());log("["+t.code+"] offline: "+os.str());
        if(cfg.once)break;waitMs(cfg.reconnectMs);continue;
      }
      conn(w,t,session,"connected","YMConnect opened");
      log("["+t.code+"] connected");
      const auto start=Steady::now();
      auto fast=start,alarms=start,operation=start,meta=start;
      int consecutiveFailures=0;bool reconnect=false;
      while(g_running){
        auto now=Steady::now();
        if(now>=fast){
          long long up=std::chrono::duration_cast<std::chrono::seconds>(now-processStarted).count();
          bool success=coreFast(r,t,session,w,++sequence,up,cfg.verbose);
          consecutiveFailures=success?0:consecutiveFailures+1;
          fast=Steady::now()+std::chrono::milliseconds(cfg.fastMs);
        }
        now=Steady::now();if(now>=alarms){coreAlarm(r,t,session,w);alarms=Steady::now()+std::chrono::milliseconds(cfg.alarmMs);}
        now=Steady::now();if(now>=operation){coreOperating(r,t,session,w);operation=Steady::now()+std::chrono::milliseconds(cfg.operatingMs);}
        now=Steady::now();if(now>=meta){extended(r,t,session,w);meta=Steady::now()+std::chrono::milliseconds(cfg.metadataMs);}
        if(cfg.once)break;
        // A heuristic (not authoritative connection state). Avoid hard restarting on one failed call.
        if(consecutiveFailures>=5){reconnect=true;log("["+t.code+"] five failed fast polls; reconnect");break;}
        waitMs(50);
      }
      YMConnect::CloseConnection(r);
      conn(w,t,session,reconnect?"reconnecting":"stopped",reconnect?"five consecutive fast read failures":"normal collector stop");
      if(cfg.once)break;
      if(g_running)waitMs(cfg.reconnectMs);
    }
    log("["+t.code+"] stopped");
  }catch(const std::exception&e){log("["+t.code+"] FATAL "+e.what());g_running=0;}
}
// ===== Built-in C++ HTTP queue sender; same source and executable =====
namespace Api {
namespace bj=boost::json;
struct Options {
    fs::path queue_dir = "./data";
    std::string base_url, token;
    fs::path token_file;
    bool allow_http = false, follow = false, dry_run = false;
    int interval_ms = 2000, connect_timeout_sec = 5, timeout_sec = 15;
    std::size_t max_per_cycle = 5000;
};

static std::string trim(std::string v) {
    std::size_t p=v.find_first_not_of(" \t\r\n");
    if(p==std::string::npos)return "";
    std::size_t e=v.find_last_not_of(" \t\r\n");
    return v.substr(p,e-p+1);
}
static Options configure(const Config& c) {
    Options o;
    o.queue_dir=c.output;
    o.base_url=c.apiUrl;
    o.token_file=c.tokenFile;
    o.allow_http=c.allowHttp;
    o.dry_run=c.apiDryRun;
    o.follow=!c.apiOnce;
    o.interval_ms=c.apiIntervalMs;
    if(!o.base_url.empty()) {
        const std::regex url(R"(^https?://(?:[A-Za-z0-9._-]+|\[[a-fA-F0-9:]+\])(?::[0-9]{1,5})?$)");
        if(!std::regex_match(o.base_url,url))
            throw std::runtime_error("--api-url must be http(s)://hostname[:port], no path");
        if(o.base_url.rfind("http://",0)==0 && !o.allow_http && !o.dry_run)
            throw std::runtime_error("Plain HTTP requires --allow-http (local dev only)");
    } else if(!o.dry_run) {
        throw std::runtime_error("--api-url required (or --api-dry-run)");
    }
    if(!o.dry_run) {
        if(o.token_file.empty())throw std::runtime_error("--token-file is required");
#ifdef __unix__
        struct stat s{};
        if(::stat(o.token_file.c_str(),&s)!=0 || !S_ISREG(s.st_mode))
            throw std::runtime_error("Token must be a regular file");
        if((s.st_mode & (S_IRWXG|S_IRWXO))!=0)
            throw std::runtime_error("Token file must have chmod 600");
#endif
        std::ifstream f(o.token_file);
        if(!f)throw std::runtime_error("Cannot read token file");
        std::ostringstream os;os<<f.rdbuf();o.token=trim(os.str());
        if(o.token.empty() || o.token.find_first_of("\r\n\t ")!=std::string::npos)
            throw std::runtime_error("Empty token or whitespace in token");
    }
    return o;
}
static bool allowedEndpoint(const std::string& p) {
    return p=="/api/v1/collector/telemetry" ||
      p=="/api/v1/collector/operating-times" ||
      p=="/api/v1/collector/alarms/snapshots" ||
      p=="/api/v1/collector/connections";
}
struct Item { std::string endpoint, body; };
static Item parseRecord(const std::string& record, const fs::path& file, std::uintmax_t offset) {
    bj::error_code ec;
    bj::value root=bj::parse(record,ec);
    if(ec || !root.is_object())
        throw std::runtime_error("Invalid JSON envelope in " + file.filename().string() +
            " at byte " + std::to_string(offset));
    const auto& env=root.as_object();
    const auto* ep=env.if_contains("endpoint");
    const auto* pa=env.if_contains("payload");
    if(!ep || !ep->is_string() || !pa || !pa->is_object())
        throw std::runtime_error("Queue must contain endpoint:string and payload:object at byte " +
            std::to_string(offset));
    std::string endpoint(ep->as_string().data(),ep->as_string().size());
    if(!allowedEndpoint(endpoint))
        throw std::runtime_error("Refusing unknown endpoint: " + endpoint);
    const auto* id=pa->as_object().if_contains("robot_id");
    if(!id || !(id->is_uint64() || id->is_int64()) ||
       (id->is_uint64() ? id->as_uint64()==0 : id->as_int64()<=0))
        throw std::runtime_error("Queue payload requires positive numeric robot_id at byte " +
            std::to_string(offset));
    return Item{std::move(endpoint), bj::serialize(*pa)};
}

static std::size_t capture(void* ptr, std::size_t size, std::size_t n, void* state) {
    std::string& out=*static_cast<std::string*>(state);
    const std::size_t bytes=size*n;
    if(out.size()<1024) out.append(static_cast<const char*>(ptr),std::min(bytes,1024-out.size()));
    return bytes;
}
struct HttpResult {long code=0; bool transport_ok=false; std::string detail;};
static HttpResult send(CURL* curl, const Options& o, const Item& item) {
    CURLcode ret;
    std::string response;
    struct curl_slist* headers=nullptr;
    headers=curl_slist_append(headers,"Accept: application/json");
    headers=curl_slist_append(headers,"Content-Type: application/json");
    const std::string auth="Authorization: Bearer " + o.token;
    headers=curl_slist_append(headers,auth.c_str());
    std::string url=o.base_url + item.endpoint;
    curl_easy_reset(curl);
    curl_easy_setopt(curl,CURLOPT_URL,url.c_str());
    curl_easy_setopt(curl,CURLOPT_POST,1L);
    curl_easy_setopt(curl,CURLOPT_POSTFIELDS,item.body.c_str());
    curl_easy_setopt(curl,CURLOPT_POSTFIELDSIZE_LARGE,static_cast<curl_off_t>(item.body.size()));
    curl_easy_setopt(curl,CURLOPT_HTTPHEADER,headers);
    curl_easy_setopt(curl,CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT,static_cast<long>(o.connect_timeout_sec));
    curl_easy_setopt(curl,CURLOPT_TIMEOUT,static_cast<long>(o.timeout_sec));
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(curl,CURLOPT_USERAGENT,"RMS-YMConnect-CPP-Dispatcher/3");
    curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,&capture);
    curl_easy_setopt(curl,CURLOPT_WRITEDATA,&response);
#ifdef CURLOPT_PROTOCOLS_STR
    curl_easy_setopt(curl,CURLOPT_PROTOCOLS_STR,"http,https");
#endif
    ret=curl_easy_perform(curl);
    long status=0;
    if(ret==CURLE_OK) curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
    curl_slist_free_all(headers);
    return {status,ret==CURLE_OK,ret==CURLE_OK?response:curl_easy_strerror(ret)};
}
static bool isRetryable(const HttpResult& r) {
    return !r.transport_ok || r.code==408 || r.code==429 || r.code>=500;
}
static void writeCheckpoint(const fs::path& path, std::uintmax_t offset) {
    fs::path tmp=path;
    tmp+=".tmp";
    {
        std::ofstream f(tmp,std::ios::binary|std::ios::trunc);
        if(!f)throw std::runtime_error("Cannot write checkpoint temp file");
        f<<offset<<'\n';f.flush();
        if(!f.good())throw std::runtime_error("Checkpoint flush failed");
    }
#ifdef __unix__
    {
        int fd=::open(tmp.c_str(),O_RDONLY);
        if(fd<0)throw std::runtime_error("Checkpoint open for fsync failed");
        int e=::fsync(fd); ::close(fd);
        if(e!=0)throw std::runtime_error("Checkpoint fsync failed");
    }
#endif
    // POSIX rename is atomic when temp and checkpoint are on same filesystem.
    // Windows needs explicit removal of destination prior to rename.
#ifdef _WIN32
    if(fs::exists(path))fs::remove(path);
#endif
    fs::rename(tmp,path);
#ifdef __unix__
    {
        int fd=::open(path.parent_path().c_str(),O_RDONLY);
        if(fd>=0) { ::fsync(fd); ::close(fd); }
    }
#endif
}
static std::uintmax_t readCheckpoint(const fs::path& path) {
    if(!fs::exists(path))return 0;
    std::ifstream f(path);
    std::string str;std::getline(f,str);
    if(!f || str.empty() || str.find_first_not_of("0123456789")!=std::string::npos)
        throw std::runtime_error("Invalid checkpoint: " + path.string());
    return static_cast<std::uintmax_t>(std::stoull(str));
}
// Ensure exactly one dispatcher advances checkpoints for this queue directory.
// The file lock is released by the OS when this process exits.
class ExclusiveQueueLock {
#ifdef __unix__
    int fd_=-1;
#endif
public:
    explicit ExclusiveQueueLock(const Options& o) {
        if(o.dry_run) return;
#ifdef __unix__
        auto path=o.queue_dir/".api-dispatcher.lock";
        fd_=::open(path.c_str(), O_CREAT|O_RDWR,0600);
        if(fd_<0)throw std::runtime_error("Cannot create API queue lock");
        if(::flock(fd_, LOCK_EX|LOCK_NB)!=0) {
            ::close(fd_);fd_=-1;
            throw std::runtime_error("Another RMSDispatcher already uses this queue directory");
        }
#else
        // Windows users must run only one dispatcher for a given queue folder.
        // Production target is Ubuntu Mini PC, which has kernel-backed flock.
        (void)o;
#endif
    }
    ExclusiveQueueLock(const ExclusiveQueueLock&)=delete;
    ExclusiveQueueLock& operator=(const ExclusiveQueueLock&)=delete;
    ~ExclusiveQueueLock() {
#ifdef __unix__
        if(fd_>=0) { ::flock(fd_,LOCK_UN); ::close(fd_); }
#endif
    }
};
struct CycleResult {std::size_t processed=0;bool retry=false;};
static CycleResult cycle(const Options& o,CURL* curl) {
    std::vector<fs::path> files;
    for(const auto& e:fs::directory_iterator(o.queue_dir)) {
        if(!e.is_regular_file())continue;
        std::string name=e.path().filename().string();
        if(name.size()>=16 && name.substr(name.size()-16)==".api-queue.jsonl")
            files.push_back(e.path());
    }
    std::sort(files.begin(),files.end());
    fs::path cpdir=o.queue_dir/".api-checkpoints";
    if(!o.dry_run)fs::create_directories(cpdir);
    CycleResult result;
    for(const auto& file:files) {
        fs::path cp=cpdir/(file.filename().string()+".offset");
        std::uintmax_t offset=o.dry_run?0:readCheckpoint(cp);
        auto fileSize=fs::file_size(file);
        if(offset>fileSize)throw std::runtime_error("Queue was truncated after checkpoint: " +file.string());
        std::ifstream f(file,std::ios::binary);
        if(!f) throw std::runtime_error("Cannot open queue: " + file.string());
        f.seekg(static_cast<std::streamoff>(offset));
        for(;;){
            std::string line;
            const std::uintmax_t start=offset;
            if(!std::getline(f,line))break;
            // Only process complete newline-terminated records.
            // If writer is still appending, let it finish and retry later.
            if(f.eof())break;
            offset += line.size()+1;
            if(line.empty())throw std::runtime_error("Blank queue line at byte " + std::to_string(start));
            const Item item=parseRecord(line,file,start);
            if(o.dry_run) {
                std::cout<<"[DRY] "<<file.filename().string()<<" @"<<start
                  <<" POST "<<item.endpoint<<" ("<<item.body.size()<<" bytes)\n";
            } else {
                auto res=send(curl,o,item);
                if(res.transport_ok && res.code>=200 && res.code<300) {
                    writeCheckpoint(cp,offset);
                } else {
                    std::cerr<<"[HTTP] "<<file.filename().string()<<" @"<<start
                      <<" "<<item.endpoint<<" status="<<res.code
                      <<" error="<<res.detail<<"\n";
                    if(isRetryable(res) && o.follow)return {result.processed,true};
                    throw std::runtime_error("Dispatch stopped; checkpoint was not advanced");
                }
            }
            ++result.processed;
            if(result.processed>=o.max_per_cycle)return result;
        }
    }
    return result;
}

static void run(const Options& o, std::atomic<bool>& healthy) {
    try {
        ExclusiveQueueLock lock(o);
        CURL* curl=curl_easy_init();
        if(!curl)throw std::runtime_error("curl_easy_init failed");
        do {
            CycleResult r=cycle(o,curl);
            if(r.processed)log(std::string("[API] ")+std::to_string(r.processed)+
                (o.dry_run?" validated (no POST)":" sent"));
            if(r.retry)log("[API] Transient failure; pending queue retained");
            if(!o.follow)break;
            auto until=Steady::now()+std::chrono::milliseconds(o.interval_ms);
            while(g_running && Steady::now()<until)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }while(g_running);
        curl_easy_cleanup(curl);
    }catch(const std::exception& e) {
        healthy=false;
        log(std::string("[API] Dispatch stopped: ")+e.what()+"; JSONL queue remains on disk");
    }
}
} // namespace Api

int main(int argc,char** argv) {
    std::signal(SIGINT,stop);
#ifdef SIGTERM
    std::signal(SIGTERM,stop);
#endif
    try {
        Config cfg=parse(argc,argv);
        fs::create_directories(cfg.output);
        bool apiEnabled=cfg.apiOnly || cfg.apiDryRun || !cfg.apiUrl.empty();
        std::optional<Api::Options> options;
        if(apiEnabled) options=Api::configure(cfg); // fail before YMConnect polling
        std::atomic<bool> healthy{true};
        // libcurl global init must run before worker threads are created.
        if(apiEnabled && curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)
            throw std::runtime_error("curl_global_init failed");
        if(cfg.apiOnly) {
            Api::run(*options,healthy);
            if(apiEnabled)curl_global_cleanup();
            return healthy?0:2;
        }
        std::vector<std::thread> workers;
        // Collector workers and API sender run concurrently inside ONE executable.
        std::thread apiThread;
        if(apiEnabled && !cfg.once)
            apiThread=std::thread([&]{Api::run(*options,healthy);});
        for(const Target& t:cfg.robots)workers.emplace_back(worker,cfg,t);
        for(auto& t:workers)t.join();
        if(cfg.once && apiEnabled){
            // Batch replay after the one-time read.
            Api::Options opt=*options;opt.follow=false;
            Api::run(opt,healthy);
        }
        g_running=0;
        if(apiThread.joinable())apiThread.join();
        if(apiEnabled)curl_global_cleanup();
        if(!healthy)std::cerr<<"[WARN] API sender failed; queued files can be retried with --api-only\n";
        return healthy?0:2;
    }catch(const std::exception& e) {
        std::cerr<<"[FATAL] "<<e.what()<<"\n";usage();return 1;
    }
}

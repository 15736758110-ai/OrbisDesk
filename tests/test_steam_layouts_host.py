#!/usr/bin/env python3
"""Issue 278: the Steam client's community controller layout query (native/steam/steam_layouts.inc.cpp).

Builds the QueryFiles request and checks its fields (consumer app 241100, matching file type 15, the app=<id>
key-value tag), parses a QueryFiles reply made here, and checks the log-safe title and the layout file name. The
CM and HTTP calls are stubs: this check makes no network request."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
playden = root / 'upstream/playden-ps5'
code = r'''#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cstdlib>
#include <cstdarg>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include "steam/backend/cm_client.h"
#include "steam/backend/http_client.h"
#include "steam/backend/proto_wire.h"
#include "steam/backend/json.h"
#include "steam/backend/ws_client.h"
#include "steam/secret.h"
#include "steam_session.h"
#include <mutex>
#include <fstream>
#include <sstream>
#include "hw_install_key.h"
#define STEAM_LAYOUT_DIR "@LAYOUTS@"
#define CA_BUNDLE "cacert.pem"
#define DATA_DIR "steam-data"
namespace steam = playden::steam;
namespace orbisdesk {
std::string WindowsBasename(const std::string& w){auto i=w.find_last_of("\\/");return i==std::string::npos?w:w.substr(i+1);}
std::string WindowsFolder(const std::string& w){auto i=w.find_last_of("\\/");return i==std::string::npos?"":w.substr(0,i);}
std::string WindowsToUnix(const std::string&){return "";}
bool PathExists(const std::string& p){struct stat st;return stat(p.c_str(),&st)==0;}
}
struct Context{steam::HttpClient* http=nullptr;steam::CmClient* cm=nullptr;};
struct Shell{Context& context;const playden::StoredSession& session;};
void Splash(const std::string&,int=-1){}
void note(const char* f,...){va_list a;va_start(a,f);vprintf(f,a);va_end(a);puts("");}
bool WriteText(const std::string& p,const std::string& text,mode_t){std::ofstream f(p);f<<text;return bool(f);}
bool ReadAll(const std::string& p,std::string* text,int* e){std::ifstream f(p);if(!f){*e=2;return false;}
  std::stringstream s;s<<f.rdbuf();*text=s.str();return true;}
bool DeviceSeed(const std::string&,std::string*){return false;}
// inside an unnamed namespace, as steam_client.cpp includes it: what main doesn't reach isn't built
namespace {
#include "steam/steam_layouts.inc.cpp"
std::uint32_t StoreAppByName(const std::string&,const std::string&,const std::string&,bool){return 0;}
bool GuardedNetworkStart(int*){return false;}
}  // namespace
int main(){
  auto q=LayoutQuery(22330);
  steam::proto::Reader r(q);steam::proto::Field f;int n=0;
  while(r.Next(&f)){n++; if(f.number==34){steam::proto::Reader kv;r.Submessage(f,&kv);steam::proto::Field k;kv.Next(&k);if(k.AsString()!="app")return 2;kv.Next(&k);if(k.AsString()!="22330")return 3;}
    if(f.number==5&&f.value!=241100)return 4; if(f.number==12&&f.value!=15)return 5;}
  if(n!=6)return 6;
  steam::proto::Writer d;d.AddFixed64(2,1234567890123ull);d.AddVarint(8,900);d.AddString(10,"https://example/ugc/1");d.AddString(16,"KB \"layout\"\x01");
  steam::proto::Writer resp;resp.AddVarint(1,42);resp.AddMessage(2,d);resp.AddMessage(2,d);
  std::uint32_t total=0;auto files=LayoutResults(resp.bytes(),&total);
  if(total!=42||files.size()!=2||files[0].id!=1234567890123ull||files[0].size!=900||files[0].url!="https://example/ugc/1")return 7;
  if(LogSafe(files[0].title)!="KB ?layout??")return 8;
  if(LayoutName("C:\\Games\\Oblivion\\Oblivion.EXE")!="oblivion.exe")return 9;
  { /* 06.05 console: QueryFiles gave result and a varint id only */
    steam::proto::Writer d2;d2.AddVarint(1,1);d2.AddVarint(2,3005504321ull);
    steam::proto::Writer r2;r2.AddVarint(1,199);r2.AddMessage(2,d2);
    std::uint32_t t2=0;auto f2=LayoutResults(r2.bytes(),&t2);
    if(t2!=199||f2.size()!=1||f2[0].id!=3005504321ull||!f2[0].url.empty())return 10;
    f2.push_back(LayoutFile());f2[1].id=77;
    if(LayoutDetailsForm(f2)!="itemcount=2&publishedfileids%5B0%5D=3005504321&publishedfileids%5B1%5D=77")return 11;
    const char* json="{\"response\":{\"result\":1,\"resultcount\":2,\"publishedfiledetails\":["
      "{\"publishedfileid\":\"3005504321\",\"result\":1,\"file_url\":\"https://cdn/ugc/x/\",\"file_size\":\"4567\",\"title\":\"KB+M\"},"
      "{\"publishedfileid\":\"77\",\"result\":9}]}}";
    if(LayoutDetails(json,&f2)!=1||f2[0].url!="https://cdn/ugc/x/"||f2[0].size!=4567||f2[0].title!="KB+M"||!f2[1].url.empty())return 12;
    if(LayoutDetails("{}",&f2)!=-1)return 13;
  }
  { /* issue 386: a shared launcher's files are its install's; an install without its own reads the launcher's */
    const std::string duke="Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\DOSBox.exe";
    const std::string other="Z:\\orbisdesk\\gog-games\\1207658901\\DOSBOX\\DOSBox.exe";
    if(LayoutName(duke)!="dosbox.exe@gog-1207658730"||LayoutShared(LayoutName(duke))!="dosbox.exe"||!LayoutShared("oblivion.exe").empty())return 20;
    mkdir(kLayoutDir,0755);
    WriteText(LayoutPath("dosbox.exe",".app"),"434050 user\n",0644);
    WriteText(LayoutPath("dosbox.exe",".vdf"),"layout\n",0644);
    std::string source;
    if(LayoutApp(LayoutName(duke),&source)!=434050||source!="user"||OverlayLayoutApp(other,0)!=434050)return 21;
    if(OverlayLayoutApp(other,22330)!=22330||OverlayLayoutApp(duke,0)!=434050)return 22;
    if(!orbisdesk::PathExists(LayoutPath("dosbox.exe@gog-1207658901",".app")))return 23;
    /* clearing an install's own leaves the launcher's; clearing what an install reads from the launcher removes that */
    if(OverlayLayoutApp(other,kLayoutAppClear)!=434050||orbisdesk::PathExists(LayoutPath("dosbox.exe@gog-1207658901",".app")))return 24;
    if(OverlayLayoutApp(duke,kLayoutAppClear)!=0||orbisdesk::PathExists(LayoutPath("dosbox.exe",".app"))||
       orbisdesk::PathExists(LayoutPath("dosbox.exe",".vdf")))return 25;
    if(OverlayLayoutApp(duke,0)!=0||OverlayLayoutApp(other,0)!=0)return 26;
    /* any other program: its own file, cleared */
    const std::string oblivion="C:\\Games\\Oblivion\\Oblivion.exe";
    if(OverlayLayoutApp(oblivion,22330)!=22330||OverlayLayoutApp(oblivion,kLayoutAppClear)!=0||
       orbisdesk::PathExists(LayoutPath("oblivion.exe",".app")))return 27;
    if(OverlayLayoutApp(oblivion,kLayoutAppClear)!=0)return 28;  /* nothing to clear */
  }
  { /* a game that reads the pad as XInput (native/hw_pad.c's <exe>.xinput): Play doesn't ask Steam */
    mkdir(STEAM_LAYOUT_DIR,0777);
    const std::string mark=std::string(STEAM_LAYOUT_DIR)+"/tq.exe.xinput";
    unlink(mark.c_str());
    if(!SteamLayoutWanted("Z:\\Games\\TQ.exe"))return 14;
    FILE* f=fopen(mark.c_str(),"w");if(!f)return 15;fputs("odxinput 1\n",f);fclose(f);
    if(SteamLayoutWanted("Z:\\Games\\TQ.exe")||!SteamLayoutWanted("Z:\\Games\\Oblivion.exe"))return 16;
    /* STEAM APP set by the user: the mark is turned off, not removed, and the game's layouts are wanted again */
    if(OverlayLayoutApp("Z:\\Games\\TQ.exe",475150)!=475150||LayoutXinputGame("tq.exe"))return 17;
    {std::string text;int error=0;if(!ReadAll(mark,&text,&error)||text!="odxinput 0 user\n")return 18;}
    if(!SteamLayoutWanted("Z:\\Games\\TQ.exe"))return 19;
    unlink(LayoutPath("tq.exe",".app").c_str());
    unlink(mark.c_str());
  }
  puts("ok");return 0;}
namespace playden::steam {
const char* CmErrorName(CmError){return "stub";}
const char* HttpErrorName(HttpError){return "stub";}
HttpResponse HttpClient::Perform(const HttpRequest&,const std::atomic<bool>&){return {};}
CmError CmClient::WithServiceSession(const StoredSession&,std::uint32_t,const std::atomic<bool>&,
  const std::function<CmError(const ServiceCall&,std::uint64_t)>&){return CmError::kNone;}
}
'''
with tempfile.TemporaryDirectory() as work:
    source = pathlib.Path(work) / 'check.cpp'
    binary = pathlib.Path(work) / 'check'
    source.write_text(code.replace("@LAYOUTS@", str(pathlib.Path(work) / 'layouts')))
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
                    '-Wno-unused-parameter', '-Wno-unused-function', '-O1', '-fsanitize=address,undefined', '-fno-sanitize=vptr',
                    f'-I{root / "native"}', f'-I{root / "native/steam"}', f'-I{playden / "src"}',
                    f'-I{playden / "include"}', str(source), str(playden / 'src/steam/backend/proto_wire.cpp'), str(playden / 'src/steam/backend/json.cpp'),
                    '-o', str(binary)], check=True)
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    lines = result.stdout.strip().splitlines()
    assert result.returncode == 0 and lines[-1:] == ['ok'], (result.returncode, result.stdout, result.stderr)
    assert 'PWSTEAM layout skip exe=tq.exe reason=xinput-game' in lines, lines
print('steam layouts host test passed')

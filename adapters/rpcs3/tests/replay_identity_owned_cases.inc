
namespace fs=std::filesystem;
namespace id=replay::identity;
static std::string mode;
static fs::path root;
static id::Artifacts artifacts;
static Fixture* selected=nullptr;
static unsigned captures=0,notifies=0,frame_calls=0;
static bool revoked=false;
static unsigned identity_calls=0,revoke_at=0;
static void write(const fs::path& p,const std::string& data){std::ofstream f(p,std::ios::binary);f<<data;check(bool(f),"fixture artifact write succeeded");}
static void prepare_files(const fs::path& p) {
 fs::create_directories(p/"firmware/sys");fs::create_directories(p/"firmware/empty");
 write(p/"content.elf","real-file-fixture-content");
 write(p/"native.exe","real-file-fixture-build");
 write(p/"profile.yml","PPU: interpreter\nRenderer: Null\n");
 if(mode=="identity-oracle-order"){write(p/"firmware/sys/b.sprx","firmware-b");write(p/"firmware/sys/a.sprx","firmware-a");}
 else {write(p/"firmware/sys/a.sprx","firmware-a");write(p/"firmware/sys/b.sprx","firmware-b");}
 artifacts={p/"content.elf",p/"firmware",p/"native.exe",p/"profile.yml",{{"native-profile","fixture-v1"}}};
}
static std::vector<uint8_t> envelope(Fixture& f) {
 id::Identity actual;check(id::capture(artifacts,actual,f.error),"identity hashes real artifacts");
 std::vector<uint8_t> out;check(id::pack(actual,f.bytes(),out,f.error),"identity envelope wraps real RPL2");return out;
}
static void unchanged(Fixture& f) {
 check(f.common.held_mask_.load()==0&&!f.common.restore_validated_.load()&&f.d1==0&&f.d2==0,"rejection has no Common/native input effect");
 mcp::Gate::Reader reader;check(f.gate.read(reader,f.error)&&reader.journal().events().empty(),"rejection preserves original journal");
}
static void run() {
 Fixture f;selected=&f;prepare_files(root);
 native::CaptureIdentity provider=[](id::Identity& out,std::string& error){
   if(revoked){if(mode=="checkpoint-zero")return true;error="fixture provider revoked";return false;}
   const bool ok=id::capture(artifacts,out,error);++identity_calls;
   if((mode=="save-final-revoke"&&identity_calls==2)||(mode=="save-last-revoke"&&identity_calls==revoke_at))selected->cut.held=false;
   return ok;
 };
 if(mode=="missing")provider={};
 if(mode=="zero")provider=[](id::Identity&,std::string&){return true;};
 if(mode=="read-failure")provider=[](id::Identity& out,std::string& error){auto bad=artifacts;bad.content/="missing";return id::capture(bad,out,error);};
 check(native::configure_owned([]{++frame_calls;if(mode=="frame-mutate")write(artifacts.content,"changed-in-frame-callback");return uint64_t{0};},
   [](const auto&,const mcp::ReadBorrow& borrow,replay::ObservedWitness& out,std::string& error){
     ++captures;check(borrow.check(error),"real owned save/capture borrow remains valid");
     out.domains={11,22,33,44}; // Controlled fixture values; never Native completeness.
     if(mode=="save-mutate")write(artifacts.content,"changed-inside-real-capture-callback");
     if(mode=="missing-domain")out.domains[2].reset();
     if(mode=="final-mutate")write(artifacts.content,"changed-before-real-notify");
     return true;
   },
   [](const mcp::ReadBorrow& borrow,const InputReceipt& receipt,std::string& error){
     ++notifies;
     const bool accepted=mcp_bridge::notify_validated(selected->gate,selected->common,borrow,receipt,error);
     if(mode=="notify-mutate")write(artifacts.content,"changed-inside-validated-callback");
     return accepted;
   },f.error,provider),"owned callbacks install through actual API");
 if(mode=="spu-health-save"||mode=="spu-health-begin") {
   namespace health=emucap_rpcs3::native_spu_vertical;
   auto bytes=envelope(f);InputCommit context;
   check(f.common.prepare_restore_input(1,context,f.error),"actual Common context before health rejection");
   health::healthy=false;std::vector<uint8_t> output{9,8,7};
   const bool accepted=mode=="spu-health-save"?
     native::save_owned(f.cut,f.common.input_target(),output,f.error):
     native::begin_owned(f.cut,f.common.input_target(),bytes,0,context,f.error);
   check(!accepted&&health::health_probes==1&&f.error=="controlled SPU health fixture rejected","production save/begin wires rejecting SPU health first");
   check(output==std::vector<uint8_t>({9,8,7}),"health rejection preserves caller output");
   check(identity_calls==0&&frame_calls==0&&captures==0&&notifies==0,"health rejection precedes all identity/frame/capture/notify callbacks");
   check(native::publication_calls==0&&native::result==native::Result::live&&!native::owned_runtime().replay.active(),"health rejection has no restore publication or active replay");
   unchanged(f);health::healthy=true;
   if(mode=="spu-health-save") {
     check(native::save_owned(f.cut,f.common.input_target(),output,f.error)&&health::health_probes==2,"controllable healthy fixture permits actual save path");
     check(identity_calls>0&&frame_calls>0&&captures==1,"healthy save reaches real callbacks");
   }else {
     check(native::begin_owned(f.cut,f.common.input_target(),bytes,0,context,f.error)&&health::health_probes==2,"controllable healthy fixture permits actual begin path");
     check(native::publication_calls==1&&native::result==native::Result::pending,"healthy begin publishes through actual wiring");
   }
   return;
 }
 if(mode=="missing"||mode=="zero"||mode=="read-failure"||mode=="save-mutate"||mode=="missing-domain"||mode=="save-final-revoke"||mode=="save-last-revoke") {
   std::vector<uint8_t> out{9,8,7};
   check(!native::save_owned(f.cut,f.common.input_target(),out,f.error),"owned save rejects missing/mutated actual identity or incomplete witness");
   check(out==std::vector<uint8_t>({9,8,7}),"rejected owned save preserves caller output");
   if(mode=="missing"||mode=="zero"||mode=="read-failure") {
     auto bytes=envelope(f);std::vector<uint8_t> raw{5,4};
     check(!native::admit_identity(bytes,0,raw,f.error)&&raw==std::vector<uint8_t>({5,4}),"missing actual provider rejects ingress without replacing output");
     InputCommit context;check(f.common.prepare_restore_input(1,context,f.error),"real context for missing-provider owned begin");
     check(!native::begin_owned(f.cut,f.common.input_target(),bytes,0,context,f.error),"missing actual provider rejects owned begin before journal effects");
     fs::create_directory(root/"restart-home");
     ::setenv("EMUCAP_RPCS3_WRAPPER","/unreached-wrapper",1);
     ::setenv("EMUCAP_RPCS3_BASE_HOME",(root/"restart-home").c_str(),1);
     check(!native::restart(bytes,0,artifacts.content.string(),f.error)&&fs::is_empty(root/"restart-home"),"missing actual provider rejects restart before mkdir/write/exec");
   }
   if(mode=="save-last-revoke")check(identity_calls==revoke_at,"last identity provider was actually reached");
   unchanged(f);return;
 }
 if(mode=="save"||mode=="save-count") {
   std::vector<uint8_t> out{9};check(native::save_owned(f.cut,f.common.input_target(),out,f.error),"actual owned save emits bound envelope");
   id::Identity actual,saved;replay::Snapshot snapshot;std::vector<uint8_t> raw;
   check(id::capture(artifacts,actual,f.error)&&id::unpack(out,actual,saved,snapshot,raw,f.error),"saved identity matches actual files");
   check(snapshot.witness==std::array<uint64_t,4>{11,22,33,44},"four witnesses remain unchanged");
   if(mode=="save-count")std::printf("IDENTITYCALLS %u\n",identity_calls);
   unchanged(f);return;
 }
 auto bytes=envelope(f);
 if(mode=="identity-oracle"||mode=="identity-oracle-order") {
   id::Identity actual;check(id::capture(artifacts,actual,f.error),"oracle actual capture");
   std::printf("IDENTITYv1");
   for(const auto& domain:actual.domains){std::printf(" ");for(uint8_t byte:domain)std::printf("%02x",byte);}
   std::printf("\n");return;
 }
 if(mode=="wire-oracle") {
   std::printf("WIREv1 ");for(uint8_t byte:bytes)std::printf("%02x",byte);std::printf("\n");return;
 }
 if(mode=="codec-negatives") {
   for(size_t n=0;n<bytes.size();++n) {
     std::vector<uint8_t> bad(bytes.begin(),bytes.begin()+n),out{7,6};
     check(!native::admit_identity(bad,0,out,f.error)&&out==std::vector<uint8_t>({7,6}),"each truncated bound payload rejects atomically");
   }
   auto trailing=bytes;trailing.push_back(0);std::vector<uint8_t> out{7,6};
   check(!native::admit_identity(trailing,0,out,f.error)&&out==std::vector<uint8_t>({7,6}),"trailing bound payload rejects atomically");
   for(size_t domain=0;domain<4;++domain) {
     auto bad=bytes;std::fill_n(bad.begin()+12+32*domain,32,0);
     check(!native::admit_identity(bad,0,out,f.error)&&out==std::vector<uint8_t>({7,6}),"each absent identity domain rejects atomically");
   }
   auto bomb=bytes;std::fill_n(bomb.begin()+140,8,255);
   check(!native::admit_identity(bomb,0,out,f.error)&&out==std::vector<uint8_t>({7,6}),"envelope length bomb rejects atomically");
   unchanged(f);return;
 }
 if(mode=="restart-bad"||mode=="restart-good"||mode=="restart-other-content") {
   fs::create_directory(root/"restart-home");write(root/"wrapper.sh","#!/bin/sh\nexit 42\n");
   fs::permissions(root/"wrapper.sh",fs::perms::owner_all);
   ::setenv("EMUCAP_RPCS3_WRAPPER",(root/"wrapper.sh").c_str(),1);
   ::setenv("EMUCAP_RPCS3_BASE_HOME",(root/"restart-home").c_str(),1);
   ::unsetenv("EMUCAP_RPCS3_RESTARTS");
   if(mode=="restart-bad"||mode=="restart-other-content") {
     auto target=artifacts.content;
     if(mode=="restart-bad")write(artifacts.content,"changed-before-posix-restart");
     else {target=root/"different-content.elf";write(target,"different-exec-target");}
     check(!native::restart(bytes,0,target.string(),f.error),"changed real content/exec target rejects actual restart");
     check(fs::is_empty(root/"restart-home")&&!std::getenv("EMUCAP_RPCS3_RESTARTS"),"rejected restart preserves original filesystem/environment");
   } else {
     const auto child=::fork();check(child>=0,"real POSIX child created");
     if(child==0){(void)native::restart(bytes,0,artifacts.content.string(),f.error);::_exit(7);}
     int status=0;check(::waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==42,"matching bound journal reaches actual POSIX wrapper exec");
     check(fs::is_directory(root/"restart-home/restart-1")&&fs::is_regular_file(root/"restart-home/restart-1.replay"),"matching restart creates isolated home and replay envelope");
   }
   unchanged(f);return;
 }
 if(mode=="profile-args") {
   fs::path selected_config="/unchanged";
   for(const std::vector<std::string>& args:std::vector<std::vector<std::string>>{{"app"},{"app","--config"},{"app","--config","a","--config","b"},{"app","--config=a"},{"app","--config","--no-gui"}}) {
     check(!id::configuration_from_args(args,selected_config,f.error)&&selected_config=="/unchanged","missing/ambiguous actual config rejects atomically");
   }
   check(id::configuration_from_args({"app","--config","/path with space/profile.yml","content"},selected_config,f.error)&&selected_config=="/path with space/profile.yml","NUL-separated argv preserves a path with spaces");
   unchanged(f);return;
 }
 if(mode=="runtime-profile") {
   fs::create_directories(root/"private-selected");
   const auto config=root/"private-selected/emucap-rpcs3.yml";
   write(root/"emucap-rpcs3.yml","unselected-base");
   write(config,"selected-private-profile");
   write(config.parent_path()/"input-config.yml","actual-input");
   write(config.parent_path()/"io-policy.yml","actual-io");
   fs::create_directory_symlink(artifacts.firmware,root/"dev_flash");
   ::setenv("EMUCAP_RPCS3_FIRMWARE",root.c_str(),1);
   ::setenv("EMUCAP_RPCS3_PRIVATE_INPUT","digital-v1",1);
   id::Identity first,second;
   check(id::capture_runtime(artifacts.content.string(),first,f.error),"actual NUL process argv selects private config");
   write(root/"emucap-rpcs3.yml","another-unselected-base");
   check(id::capture_runtime(artifacts.content.string(),second,f.error)&&first.domains==second.domains,"base config is not substituted for actual --config");
   write(config,"selected-private-profile-changed");
   check(id::capture_runtime(artifacts.content.string(),second,f.error)&&first.domains[3]!=second.domains[3],"actual selected config affects identity");
   write(config,"selected-private-profile");
   write(config.parent_path()/"input-config.yml","changed-actual-input");
   check(id::capture_runtime(artifacts.content.string(),second,f.error)&&first.domains[3]!=second.domains[3],"actual selected input companion affects identity");
   fs::remove(config.parent_path()/"io-policy.yml");auto previous=second;
   check(!id::capture_runtime(artifacts.content.string(),second,f.error)&&previous.domains==second.domains,"missing selected companion preserves prior identity");
   unchanged(f);return;
 }
 if(mode=="legacy-facades") {
   emucap_rpcs3::native_mcp_input::selected=false;
   std::vector<uint8_t> output{9,8};replay::ObservedWitness witness;
   check(!native::save(0,{},witness,output,f.error)&&output==std::vector<uint8_t>({9,8}),"legacy save denies without output or provider callback");
   check(!native::begin(bytes,0,f.error),"legacy begin denies explicitly");
   check(!native::restart(bytes,0,artifacts.content.string(),f.error)&&identity_calls==0,"nonowned restart denies before provider/effects");
   unchanged(f);return;
 }
 if(mode=="content")write(artifacts.content,"changed-content");
 if(mode=="firmware")write(artifacts.firmware/"sys/a.sprx","changed-firmware");
 if(mode=="build")write(artifacts.build,"changed-native-build");
 if(mode=="profile")write(artifacts.configuration,"PPU: host-timed\n");
 if(mode=="policy")artifacts.policy["native-profile"]="different-policy";
 if(mode=="malformed")bytes[8]=2;
 if(mode=="legacy")bytes=f.bytes();
 if(mode=="ram") {
   id::Identity actual;std::vector<uint8_t> ram=f.bytes(true);
   check(id::capture(artifacts,actual,f.error)&&id::pack(actual,ram,bytes,f.error),"bound legacy RAM event fixture");
 }
 InputCommit context;
 if(mode=="content"||mode=="firmware"||mode=="build"||mode=="profile"||mode=="policy"||mode=="malformed"||mode=="legacy"||mode=="ram") {
   check(f.common.prepare_restore_input(0,context,f.error),"original actual Common context exists before rejection");
   check(!mcp_bridge::prepare_restore(f.common,bytes,0,context,f.error),"incompatible identity/unsupported RAM rejects before Common ingress");
   InputWriter writer;InputRequest request;
   check(context.acquire(f.common.input_target(),request,InputPurpose::restore,writer,f.error),"failed ingress preserves original selected context");
   unchanged(f);return;
 }
 check(mcp_bridge::prepare_restore(f.common,bytes,0,context,f.error),"matching real identity selects actual Common context");
 if(mode=="begin-mutate") {
   write(artifacts.content,"changed-after-context-selection");
   check(!native::begin_owned(f.cut,f.common.input_target(),bytes,0,context,f.error),"owned begin revalidates identity before journal mutation");
   unchanged(f);return;
 }
 check(native::begin_owned(f.cut,f.common.input_target(),bytes,0,context,f.error),"owned begin receives identity-admitted actual journal");
 if(mode=="spu-health-evaluate") {
   namespace health=emucap_rpcs3::native_spu_vertical;
   const auto before_identity=identity_calls,before_frame=frame_calls,before_capture=captures,before_notify=notifies;
   const auto before_publications=native::publication_calls,before_probes=health::health_probes;
   auto journal_bytes=[&]{
     mcp::Gate::Reader reader;check(f.gate.read(reader,f.error),"actual pending replay journal reader");
     replay::Snapshot snapshot;snapshot.position={20,7,2};snapshot.witness={11,22,33,44};snapshot.events=reader.journal().events();
     std::vector<uint8_t> output;check(replay::encode(snapshot,output,f.error),"canonical full pending event journal encoded");return output;
   };
   const auto before_journal=journal_bytes();
   f.cut.value.position={10,7,1};health::healthy=false;
   check(!native::evaluate_owned(f.cut,false,f.error)&&health::health_probes==before_probes+1&&f.error=="controlled SPU health fixture rejected","production evaluate wires rejecting SPU health first");
   check(identity_calls==before_identity&&frame_calls==before_frame&&captures==before_capture&&notifies==before_notify,"evaluate health rejection precedes every callback");
   check(native::publication_calls==before_publications&&native::result==native::Result::pending&&native::owned_runtime().replay.active(),"evaluate health rejection preserves pending replay without publication");
   check(f.common.held_mask_.load()==0&&!f.common.restore_validated_.load()&&f.d1==0&&f.d2==0,"evaluate health rejection leaves Common/native input unchanged");
   check(journal_bytes()==before_journal,"evaluate health rejection preserves every original journal event field");
   health::healthy=true;
   check(native::evaluate_owned(f.cut,false,f.error)&&health::health_probes==before_probes+2,"controllable healthy fixture resumes actual evaluate path");
   check(f.d2==64&&notifies==0&&identity_calls>before_identity&&frame_calls>before_frame,"healthy evaluate applies exactly the first actual event");
   return;
 }
 if(mode=="checkpoint-mutate"||mode=="checkpoint-zero"||mode=="checkpoint-fail") {
   if(mode=="checkpoint-mutate")write(artifacts.content,"changed-before-event");
   else revoked=true;
   f.cut.value.position={10,7,1};
   check(!native::evaluate_owned(f.cut,false,f.error),"event boundary rejects changed identity");
   check(f.d1==0&&f.d2==0&&f.common.held_mask_.load()==0&&notifies==0,"identity failure precedes replay input effect and notify");
   return;
 }
 f.cut.value.position={10,7,1};
 if(mode=="frame-mutate") {
   check(!native::evaluate_owned(f.cut,false,f.error)&&f.d2==0&&notifies==0,"frame identity mutation rejects before native input effect");
   return;
 }
 check(native::evaluate_owned(f.cut,false,f.error),"owned replay reaches exact first event");
 check(f.d2==64&&f.common.held_mask_.load()==0,"recorded event applies once before target");
 f.cut.value.position={20,7,2};
 bool result=native::evaluate_owned(f.cut,false,f.error);
 if(mode=="notify-mutate") {
   check(!result&&native::result==native::Result::failed&&notifies==1&&!native::owned_runtime().replay.active(),"notify identity mutation is terminal failure, no restored publication");
   return;
 }
 if(mode=="final-mutate") {
   check(!result&&notifies==0&&!f.common.restore_validated_.load(),"identity changed during capture cannot publish validated restore");
   return;
 }
 check(result&&f.common.restore_validated_.load()&&notifies==1,"matching identity closes real Common restore once");
 {mcp::Gate::Reader reader;check(f.gate.read(reader,f.error)&&reader.journal().events().size()==1,"restart replay does not append duplicate input");}
}
}
int main(int argc,char** argv){
 if(argc<3){return 2;}
 mode=argv[1];root=argv[2];
 if(const char* count=std::getenv("PS3_TEST_REVOKE_AT"))revoke_at=std::strtoul(count,nullptr,10);
 run();std::printf("owned identity mode=%s checks=%u failures=%u\n",mode.c_str(),checks,failures);
 return failures?1:0;
}

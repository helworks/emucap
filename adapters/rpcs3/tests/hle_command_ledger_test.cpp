#include "hle_command_ledger.h"
#include <cstdlib>
#include <iostream>
using emucap_rpcs3::hle_command::Ledger;
unsigned checks=0;
void require(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
int main(){
 Ledger l;
 require(!l.idle(),"birth is not command wait");
 require(l.wait(true),"actual initial empty wait");
 require(l.idle()&&l.completed()==0,"initial wait has no callback");
 for(unsigned i=1;i<=3;++i){
  require(l.publish(0x22000),"one publication from idle");
  require(!l.idle()&&l.posted()==i,"publication is not completion");
  require(l.consume(Ledger::Command::args),"set args head");
  require(l.consume(Ledger::Command::call),"callback actual entry");
  require(l.callback_active()&&l.completed()==i-1,"Guest marker cannot complete callback");
  require(l.returned(),"actual fast_call returned");
  require(!l.callback_active()&&!l.idle(),"return is not sleep or command wait");
  require(l.consume(Ledger::Command::sleep),"actual sleep head");
  require(!l.idle()&&l.completed()==i-1,"sleep head not empty wait");
  require(l.wait(true),"actual sleep consumed then reset FIFO wait");
  require(l.completed()==i&&l.idle(),"one completed callback");
  require(l.wait(true)&&l.completed()==i,"duplicate observation cannot double count");
 }
 Ledger early;require(early.wait(true)&&early.publish(0x22000),"setup unfinished callback");
 require(!early.wait(true)&&!early.idle()&&early.completed()==0,"empty FIFO cannot bless unfinished callback");
 Ledger busy;require(busy.wait(true)&&busy.publish(0x22000),"setup busy publication");
 require(!busy.publish(0x22000)&&busy.posted()==1,"duplicate publication rejected before post");
 Ledger wrong;require(wrong.wait(true)&&wrong.publish(0x22000),"setup wrong command");
 require(!wrong.consume(Ledger::Command::sleep)&&wrong.completed()==0,"out of order sleep rejected");
 Ledger notreset;require(!notreset.wait(false)&&!notreset.idle(),"nonreset FIFO cannot enter idle");
 Ledger noentry;require(!noentry.returned()&&noentry.completed()==0,"invented callback return rejected");
 Ledger badopd;require(badopd.wait(true)&&!badopd.publish(0)&&badopd.posted()==0,"null publication rejected");
 std::cout<<checks<<" HLE command ledger checks PASS\n";
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_input_profile.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
namespace input=emucap_rpcs3::native_input_profile;
unsigned checks=0;
void check(bool value,const char* why) {++checks;if(!value)throw std::runtime_error(why);}
int main(int argc,char** argv)
{
    if(argc==2)
    {
        input::reject_external_v1(argv[1]);
        const char effect='!'; if(write(STDOUT_FILENO,&effect,1)!=1) return 3;
        return 0;
    }
    try
    {
        int owner=0,foreign=0;std::string error;const std::string config("exact\0bytes",11);
        input::BirthSeal seal;
        check(seal.establish(config,error),"seal actual birth");
        check(seal.claim(&owner,config,error),"bind actual object");
        check(seal.valid(&owner,config,error),"retain actual identity/configuration");
        check(!seal.valid(&foreign,config,error),"foreign object admitted");
        check(!seal.valid(&owner,config,error),"identity failure did not revoke");
        input::BirthSeal changed;
        check(changed.establish(config,error)&&changed.claim(&owner,config,error),"second independent seal");
        check(!changed.valid(&owner,"exact",error),"NUL tail configuration lost");
        check(!changed.valid(&owner,config,error),"changed config became valid again");
        input::BirthSeal duplicate;
        check(duplicate.establish(config,error),"third seal");
        check(!duplicate.establish(config,error)&&!duplicate.claim(&owner,config,error),"duplicate birth accepted");
        input::BirthSeal empty;
        check(!empty.establish("",error),"empty config accepted");
        input::BirthSeal retired;
        check(retired.establish(config,error)&&retired.claim(&owner,config,error),"fourth seal");
        retired.revoke();check(!retired.valid(&owner,config,error),"retired identity accepted");
        input::BirthSeal missing;
        check(!missing.claim(&owner,config,error),"claim without birth");
        input::BirthSeal null;
        check(null.establish(config,error)&&!null.claim(nullptr,config,error),"null bound owner");
        input::BirthSeal lifetime;
        check(lifetime.establish(config,error)&&lifetime.claim(&owner,config,error),"lifetime birth");
        check(lifetime.owns(&owner,error),"bound constructor identity");
        check(lifetime.retire(&owner,error),"actual retirement");
        check(!lifetime.owns(&owner,error),"retired backing remains owned");
        check(!lifetime.retire(&owner,error),"duplicate retirement accepted");
        const auto neutral=input::neutral_birth_data_v1();
        check(neutral.len==0&&neutral.button[2]==0&&neutral.button[3]==0,"birth digital history");
        for(unsigned axis=4;axis<8;++axis)check(neutral.button[axis]==128,"birth analog is not centered");
        check(neutral.button[20]==512&&neutral.button[21]==399&&neutral.button[22]==512&&neutral.button[23]==512,
            "birth neutral sensor storage");
        check(neutral.button[63]==0,"birth final history tail");
        // Real out-of-line guard in a separate process; pipe observes whether
        // its caller reached its first effect. No clocks or deadline verdicts.
        for(const char* selection: {"digital-v1","unknown-v2",""})
        {
            int pipefd[2];check(pipe(pipefd)==0,"pipe");const auto pid=fork();check(pid>=0,"fork");
            if(pid==0)
            {
                close(pipefd[0]);if(dup2(pipefd[1],STDOUT_FILENO)<0)_exit(4);close(pipefd[1]);
                if(*selection)setenv("EMUCAP_RPCS3_PRIVATE_INPUT",selection,1);
                else unsetenv("EMUCAP_RPCS3_PRIVATE_INPUT");
                execl(argv[0],argv[0],"unknown-writer",nullptr);_exit(5);
            }
            close(pipefd[1]);char effect=0;const auto count=read(pipefd[0],&effect,1);close(pipefd[0]);
            int status=0;check(waitpid(pid,&status,0)==pid,"wait actual return");
            if(*selection)check(count==0 && WIFSIGNALED(status) && WTERMSIG(status)==SIGABRT,
                "private/unknown profile reached writer effect");
            else check(count==1 && effect=='!' && WIFEXITED(status) && WEXITSTATUS(status)==0,
                "ordinary Native writer semantics changed");
        }
        std::cout<<checks<<" private input birth/writer checks PASS; no Native bootstrap claim\n";
    }
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}

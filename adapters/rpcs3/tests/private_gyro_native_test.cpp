// Actual Native handler, Qt objects and production typed reader/guard.
#include "Input/mouse_gyro_handler.h"
#include "native_input_profile.h"
#include <QGuiApplication>
#include <QWindow>
#include <QMouseEvent>
#include <QWheelEvent>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#include <iostream>
using emucap_rpcs3::native_input_profile::Reader;
static auto snapshot(const mouse_gyro_handler& gyro)
{
    emucap_rpcs3::pad_state::Gyro value;Reader::copy(gyro,value);return value;
}
static bool same(const emucap_rpcs3::pad_state::Gyro& a,const emucap_rpcs3::pad_state::Gyro& b)
{return a.enabled==b.enabled && a.active==b.active && a.reset==b.reset && a.x==b.x && a.y==b.y && a.z==b.z;}
int main(int argc,char** argv)
{
    setenv("EMUCAP_RPCS3_PRIVATE_INPUT","digital-v1",1);
    QGuiApplication app(argc,argv);QWindow window;
    void* storage=mmap(nullptr,sizeof(mouse_gyro_handler),PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    if(storage==MAP_FAILED)return 1;
    auto* gyro=new(storage) mouse_gyro_handler;
    const auto before=snapshot(*gyro);
    if(before.enabled || before.active || before.reset || before.x!=512 || before.y!=399 || before.z!=512)return 2;
    QEvent expose(QEvent::Expose);
    QMouseEvent press(QEvent::MouseButtonPress,QPointF(2,3),QPointF(2,3),Qt::RightButton,Qt::RightButton,Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(2,3),QPointF(2,3),Qt::RightButton,Qt::NoButton,Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove,QPointF(100,200),QPointF(100,200),Qt::NoButton,Qt::RightButton,Qt::NoModifier);
    QWheelEvent wheel(QPointF(2,3),QPointF(2,3),QPoint(),QPoint(0,120),Qt::RightButton,Qt::NoModifier,Qt::NoScrollPhase,false);
    for(QEvent* event:{&expose,static_cast<QEvent*>(&press),static_cast<QEvent*>(&release),static_cast<QEvent*>(&move),static_cast<QEvent*>(&wheel)})
    {
        gyro->handle_event(event,window);
        if(!same(snapshot(*gyro),before))return 3;
    }
    for(unsigned operation=0;operation<3;++operation)
    {
        const pid_t pid=fork();if(pid<0)return 4;
        if(!pid)
        {
            const rlimit no_core{0,0};setrlimit(RLIMIT_CORE,&no_core);
            if(operation==0)gyro->set_enabled(true);
            else if(operation==1)gyro->toggle_enabled();
            else gyro->clear();
            _exit(99);
        }
        int status=0;if(waitpid(pid,&status,0)!=pid || !WIFSIGNALED(status) || WTERMSIG(status)!=SIGABRT)return 5;
        // MAP_SHARED exposes a store performed before a broken guard in child.
        if(!same(snapshot(*gyro),before))return 6;
    }
    gyro->~mouse_gyro_handler();munmap(storage,sizeof(mouse_gyro_handler));
    std::cout<<"Actual Native gyro: 5 real Qt disabled events preserve every field; 3 actual writer APIs abort with shared backing unchanged\n";
}

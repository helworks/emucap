// Numeric builder double for the actual translator methods inserted by test-vtst-writeback.py.
// The real operand types and register decoder are compiled unchanged. This tests
// value/predicate writeback, not SPIR-V serialization or GPU execution.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include <shader/usse_types.h>
#include <shader/usse_decoder_helpers.h>

int CapturedLogErrors = 0;
template<class... T> void IgnoreLog(const T&...) {}
#define LOG_DISASM(...) IgnoreLog(__VA_ARGS__)

namespace spv {
using Id = unsigned;
constexpr Id NoResult = 0;
constexpr int NoPrecision = 0;
enum Op { OpConstant, OpLoad, OpFAdd, OpFSub, OpFMul, OpFDiv, OpISub, OpDot,
    OpBitwiseAnd, OpBitwiseOr, OpBitwiseXor, OpShiftLeftLogical, OpShiftRightLogical,
    OpShiftRightArithmetic, OpDPdx, OpDPdy, OpFOrdNotEqual, OpFOrdLessThan,
    OpFOrdGreaterThan, OpFOrdEqual, OpFOrdLessThanEqual, OpFOrdGreaterThanEqual,
    OpINotEqual, OpSLessThan, OpSGreaterThan, OpIEqual, OpSLessThanEqual,
    OpSGreaterThanEqual, OpULessThan, OpUGreaterThan, OpULessThanEqual,
    OpUGreaterThanEqual, OpAll };
}
enum { GLSLstd450FMin, GLSLstd450FMax, GLSLstd450Fract, GLSLstd450Floor };
struct Value { unsigned Type; std::vector<double> Data; spv::Op Origin; };
struct NumericBuilder {
    std::map<spv::Id, Value> Values;
    unsigned Next = 1000;
    spv::Id value(unsigned type, std::vector<double> data, spv::Op origin=spv::OpLoad) {
        for (double& x : data) if (type==1 || (type>=10 && type/10==1)) x=static_cast<float>(x);
        auto id=Next++; Values[id]={type,data,origin}; return id;
    }
    unsigned makeFloatType(int) { return 1; }
    unsigned makeIntType(int) { return 2; }
    unsigned makeUintType(int) { return 3; }
    unsigned makeBoolType() { return 4; }
    unsigned makeVectorType(unsigned type,int count) { return type*10+count; }
    spv::Id makeFloatConstant(float x) { return value(1,{x},spv::OpConstant); }
    spv::Id makeIntConstant(int x) { return value(2,{double(x)},spv::OpConstant); }
    spv::Id makeUintConstant(unsigned x) { return value(3,{double(x)},spv::OpConstant); }
    unsigned getTypeId(spv::Id id) { return Values.at(id).Type; }
    int getNumComponents(spv::Id id) { return int(Values.at(id).Data.size()); }
    spv::Op getOpCode(spv::Id id) { return Values.at(id).Origin; }
    double getConstantScalar(spv::Id id) { return Values.at(id).Data[0]; }
    void setDebugSourceLocation(int,void*) {}
    spv::Id createBinOp(spv::Op op,unsigned type,spv::Id left,spv::Id right) {
        auto a=Values.at(left).Data,b=Values.at(right).Data;
        std::vector<double> result(std::max(a.size(),b.size()));
        if(op==spv::OpDot) {
            double sum=0;for(size_t i=0;i<a.size();++i)sum+=a[i]*b[i];return value(type,{sum});
        }
        for(size_t i=0;i<result.size();++i) {
            double x=a[i%a.size()],y=b[i%b.size()],z=0;
            switch(op) {
            case spv::OpFAdd:z=x+y;break;case spv::OpFSub:z=x-y;break;
            case spv::OpFMul:z=x*y;break;case spv::OpFDiv:z=x/y;break;
            case spv::OpISub:z=type==3?double(uint32_t(x)-uint32_t(y)):double(int32_t(x)-int32_t(y));break;
            case spv::OpBitwiseAnd:z=uint32_t(x)&uint32_t(y);break;
            case spv::OpBitwiseOr:z=uint32_t(x)|uint32_t(y);break;
            case spv::OpBitwiseXor:z=uint32_t(x)^uint32_t(y);break;
            case spv::OpShiftLeftLogical:z=uint32_t(x)<<uint32_t(y);break;
            case spv::OpShiftRightLogical:z=uint32_t(x)>>uint32_t(y);break;
            case spv::OpShiftRightArithmetic:z=int32_t(x)>>uint32_t(y);break;
            default:std::abort();
            }result[i]=z;
        }return value(type,result);
    }
    spv::Id createBuiltinCall(unsigned type,unsigned,int operation,std::initializer_list<spv::Id> ids) {
        auto it=ids.begin();auto a=Values.at(*it++).Data;std::vector<double>b;
        if(it!=ids.end())b=Values.at(*it).Data;
        for(size_t i=0;i<a.size();++i) {
            if(operation==GLSLstd450FMin)a[i]=std::fmin(a[i],b[i%b.size()]);
            else if(operation==GLSLstd450FMax)a[i]=std::fmax(a[i],b[i%b.size()]);
            else if(operation==GLSLstd450Fract)a[i]-=std::floor(a[i]);
            else if(operation==GLSLstd450Floor)a[i]=std::floor(a[i]);
            else std::abort();
        }return value(type,a);
    }
    spv::Id createOp(spv::Op op,unsigned type,const std::vector<spv::Id>& ids) {
        if(op==spv::OpDPdx || op==spv::OpDPdy) std::abort(); // Derivatives need a real fragment quad, not this scalar test.
        auto a=Values.at(ids[0]).Data,b=Values.at(ids[1]).Data;
        std::vector<double> result(std::max(a.size(),b.size()));
        for(size_t i=0;i<result.size();++i) {
            double x=a[i%a.size()],y=b[i%b.size()];bool z=false;
            switch(op) {
            case spv::OpFOrdNotEqual:z=!std::isnan(x)&&!std::isnan(y)&&x!=y;break;
            case spv::OpFOrdEqual:case spv::OpIEqual:z=x==y;break;
            case spv::OpINotEqual:z=x!=y;break;
            case spv::OpFOrdLessThan:case spv::OpSLessThan:case spv::OpULessThan:z=x<y;break;
            case spv::OpFOrdGreaterThan:case spv::OpSGreaterThan:case spv::OpUGreaterThan:z=x>y;break;
            case spv::OpFOrdLessThanEqual:case spv::OpSLessThanEqual:case spv::OpULessThanEqual:z=x<=y;break;
            case spv::OpFOrdGreaterThanEqual:case spv::OpSGreaterThanEqual:case spv::OpUGreaterThanEqual:z=x>=y;break;
            default:std::abort();
            }result[i]=z;
        }return value(type,result);
    }
    spv::Id createOp(spv::Op op,unsigned type,std::initializer_list<spv::Id> ids) { return createOp(op,type,std::vector<spv::Id>(ids)); }
};
namespace shader::usse {
namespace disasm {
std::string e_predicate_str(ExtPredicate) { return {}; }
std::string data_type_str(DataType) { return {}; }
std::string opcode_str(Opcode) { return {}; }
std::string operand_to_str(const Operand&,Imm4) { return {}; }
}
namespace utils {
unsigned make_vector_or_scalar_type(NumericBuilder& b,unsigned type,int count) { return count==1?type:b.makeVectorType(type,count); }
spv::Id make_uniform_vector_from_type(NumericBuilder& b,unsigned type,float x) { return b.value(type,std::vector<double>(type<10?1:type%10,x)); }
}
spv::Id postprocess_dot_result_for_store(NumericBuilder&,spv::Id result,Imm4) { return result; }
class USSETranslatorVisitor {
public:
    NumericBuilder m_b;
    unsigned std_builtins=1;
    bool m_second_program=false;
    uint64_t m_instr=0;
    struct { int cur_pc=0; } m_recompiler;
    std::array<std::array<double,1024>,int(RegisterBank::MAXIMUM)> Registers{};
    unsigned DataStores=0,PredicateStores=0;
    static int address(const Operand& op,int channel) { return op.bank==RegisterBank::FPINTERNAL?op.num*4+channel:op.num+channel; }
    spv::Id load(const Operand& op,Imm4 mask,int=0) {
        std::vector<double> data;
        for(int channel=0;channel<4;++channel)if(mask&(1<<channel)) {
            int swizzle=int(op.swizzle[channel]);double x;
            if(swizzle<4)x=Registers[int(op.bank)][address(op,swizzle)];
            else if(swizzle==4)x=0;else if(swizzle==5)x=1;else std::abort();
            if(op.flags&RegisterFlags::Absolute)x=std::abs(x);
            if(op.flags&RegisterFlags::Negative)x=-x;
            if(op.type==DataType::F16)x=float(_Float16(x));
            data.push_back(x);
        }
        unsigned base=is_float_data_type(op.type)?1:is_unsigned_integer_data_type(op.type)?3:2;
        return m_b.value(data.size()==1?base:m_b.makeVectorType(base,int(data.size())),data);
    }
    void store(const Operand& op,spv::Id id,Imm4 mask=1) {
        auto data=m_b.Values.at(id).Data;unsigned index=0;
        for(int channel=0;channel<4;++channel)if(mask&(1<<channel)) {
            double x=data[index++%data.size()];
            if(op.type==DataType::F16)x=float(_Float16(x));
            else if(op.type==DataType::UINT8)x=uint8_t(uint32_t(x));
            else if(op.type==DataType::INT8)x=int8_t(int32_t(x));
            else if(op.type==DataType::UINT16)x=uint16_t(uint32_t(x));
            else if(op.type==DataType::INT16)x=int16_t(int32_t(x));
            Registers[int(op.bank)][address(op,channel)]=x;
        }
        if(op.bank==RegisterBank::PREDICATE)++PredicateStores;else++DataStores;
    }
    // EMUCAP_ACTUAL_METHOD_DECLARATIONS
};
// EMUCAP_ACTUAL_METHOD_DEFINITIONS
}

using namespace shader::usse;
static void require(bool condition,const char* message) { if(!condition){std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1);} }
static const std::string Pattern="EMUCAP_ACTUAL_DECODER_PATTERN";
static std::map<char,unsigned> fields(uint64_t word) {
    std::map<char,unsigned> result;
    for(size_t i=0;i<64;++i)if(Pattern[i]!='0'&&Pattern[i]!='1'&&Pattern[i]!='-')result[Pattern[i]]=(result[Pattern[i]]<<1)|((word>>(63-i))&1);
    return result;
}
static uint64_t replace(uint64_t word,char field,unsigned value) {
    for(int i=63;i>=0;--i)if(Pattern[i]==field){uint64_t bit=uint64_t(1)<<(63-i);word=(word&~bit)|((uint64_t(value)&1)<<(63-i));value>>=1;}
    return word;
}
static bool run(USSETranslatorVisitor& v,uint64_t word) {
    auto f=fields(word);v.m_instr=word;
    return v.vtst(ExtPredicate(f['p']),f['s'],f['o'],f['y'],f['d'],f['r'],f['c'],f['e'],f['a'],f['v'],RepeatCount(f['t']),
        f['i'],f['z'],f['m'],f['h'],f['n'],f['b'],f['k'],f['f'],f['g'],f['w'],f['l'],f['u'],f['j'],f['q']);
}
int main() {
    constexpr uint64_t actual=0x48408a8200b2bf7cULL;
    auto f=fields(actual);
    require(f['w']==1&&f['b']==2&&f['g']==5&&f['l']==0&&f['a']==1&&f['u']==10,"real shader word must decode as F32 VMAX with PA10 writeback");
    USSETranslatorVisitor v;
    v.Registers[int(RegisterBank::FPINTERNAL)][8]=3e-8f;
    v.Registers[int(RegisterBank::FPINTERNAL)][0]=4e-8f;
    v.Registers[int(RegisterBank::PRIMATTR)][10]=.2f;
    require(run(v,actual),"real VMAX translation rejected");
    require(v.Registers[int(RegisterBank::PREDICATE)][0]==1,"real VMAX predicate changed");
    require(v.Registers[int(RegisterBank::PRIMATTR)][10]==double(4e-8f),"VTST discarded arithmetic result; PA10 retains shadow depth instead of derivative scale");
    require(v.DataStores==1&&v.PredicateStores==1,"real VTST must write exactly one data result and predicate");

    unsigned cases=1;
    for(unsigned channel=0;channel<4;++channel)for(bool enabled:{false,true})for(bool positive:{false,true})for(bool secondary:{false,true}) {
        USSETranslatorVisitor t;t.m_second_program=secondary;
        double a=positive?.125f:-.125f,b=positive?.25f:-.25f;
        t.Registers[int(RegisterBank::FPINTERNAL)][8+channel]=a;
        t.Registers[int(RegisterBank::FPINTERNAL)][channel]=b;
        auto bank=secondary?RegisterBank::SECATTR:RegisterBank::PRIMATTR;
        t.Registers[int(bank)][10]=.9f;
        auto word=replace(replace(actual,'h',channel),'w',enabled);
        require(run(t,word),"valid VTST channel rejected");
        require(t.Registers[int(RegisterBank::PREDICATE)][0]==double(positive),"writeback changed comparison predicate");
        require(t.Registers[int(bank)][10]==(enabled?std::max(a,b):double(.9f)),"writeback enable, source channel or secondary destination incorrect");
        require(t.DataStores==unsigned(enabled)&&t.PredicateStores==1,"disabled writeback touched data registers");++cases;
    }
    // Subtraction comparisons retain their old predicate but also expose the arithmetic result.
    for(bool enabled:{false,true}) {
        USSETranslatorVisitor t;t.Registers[int(RegisterBank::FPINTERNAL)][8]=2;
        t.Registers[int(RegisterBank::FPINTERNAL)][0]=3;t.Registers[int(RegisterBank::PRIMATTR)][10]=.9f;
        auto word=replace(replace(actual,'u',14),'w',enabled);
        require(run(t,word),"F32 subtract comparison rejected");
        require(t.Registers[int(RegisterBank::PREDICATE)][0]==0,"subtraction predicate changed");
        require(t.Registers[int(RegisterBank::PRIMATTR)][10]==(enabled?-1:double(.9f)),"subtraction data writeback must not store its boolean");++cases;
    }
    // Unsupported comparison/channel guards stay intact and cannot write either bank.
    for(uint64_t word:{replace(actual,'h',4),replace(replace(actual,'l',3),'u',15)}) {
        USSETranslatorVisitor t;require(!run(t,word),"unsupported VTST guard was relaxed");
        require(t.DataStores==0&&t.PredicateStores==0,"failed translation modified registers");++cases;
    }
    std::printf("PASS: %u cases use actual VTST/helper/ALU methods, real register decoder, enabled/disabled writeback and unchanged guards\n",cases);
}

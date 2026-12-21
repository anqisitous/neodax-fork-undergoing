/*
plan (integrated workflow): circuit->spec->cpp (one file, one pass, forward only)
  state: goal=validate_ranges_cpp
  skip: state(store)=不要 jp_prompt=不要 compare=不要(既知なら空振り)
  constraints: no_generalized_calculation / no_vain_comparison / hex_preferred / graduation_forward=next_offset
  bracket-sum: nx_cmd.cpp paren_balance '(' +1 '{' +1+pending ')' -(1+pending)  shorthand ({)=(( ))
  workflow: node(circuit) -> hex(spec rows) -> run(next_offset forward) ; no separate compare phase
  delete-ok: validate_ranges_{gen,main,range,range_main,types}.* は本ファイルに統合済み/未使用の分岐。参照不要。
circuit: state->fps->space->count->max_speed->max_accel->sight->separation->weights
*/
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>
struct Config {
    int32_t fps=60, spaceSize=1000, count=100;
    double  maxSpeed=1, maxAcceleration=1, sightRange=100, separationRange=20;
    std::map<std::string,double> ruleWeights;
};
enum F : uint8_t { FPS=0x01,SPACE=0x02,COUNT=0x03,MAXS=0x04,MAXA=0x05,SIGHT=0x06,SEP=0x07,WGT=0x08 };
enum K : uint8_t { IR=0xA1, DPOSLE=0xA2, WEIGHT=0xB1 }; // distinct kinds (weight != range)
struct R { uint8_t k,f; uint16_t next; int32_t lo,hi; const char* msg; };
static const R SPEC[] = {
    /*0*/ {IR,    FPS,  0x0001, 0x0001, 0x0078, "FPS は 1 以上 120 以下"},
    /*1*/ {IR,    SPACE,0x0002, 0x0064, 0x07D0, "空間サイズは 100 以上 2000 以下"},
    /*2*/ {IR,    COUNT,0x0003, 0x0001, 0x01F4, "個体数は 1 以上 500 以下"},
    /*3*/ {DPOSLE,MAXS, 0x0004, 0x0000, 0x01F4, "最大速度は 0 より大きく 500 以下"},
    /*4*/ {DPOSLE,MAXA, 0x0005, 0x0000, 0x01F4, "最大加速度は 0 より大きく 500 以下"},
    /*5*/ {DPOSLE,SIGHT,0x0006, 0x0000, 0x0000, "視界範囲は 0 より大きく、空間サイズの半分以下"},
    /*6*/ {DPOSLE,SEP,  0x0007, 0x0000, 0x0000, "分離距離は 0 より大きく、視界範囲以下"},
    /*7*/ {WEIGHT,WGT,  0xFFFF, 0x0000, 0x03E8, nullptr},
};
static void validate(const Config& c, std::vector<std::string>& e) {
    for (uint16_t i=0; i!=0xFFFF; ) { const R& r=SPEC[i];
        if (r.k==IR) { int32_t v = r.f==FPS?c.fps : r.f==SPACE?c.spaceSize : c.count;
            if (v<r.lo||v>r.hi) e.push_back(r.msg);
        } else if (r.k==DPOSLE) {
            double v = r.f==MAXS?c.maxSpeed : r.f==MAXA?c.maxAcceleration : r.f==SIGHT?c.sightRange : c.separationRange;
            double hi = r.f==SIGHT? (double)(c.spaceSize/2) : r.f==SEP? c.sightRange : (double)r.hi;
            if (!(v>0 && v<=hi)) e.push_back(r.msg);
        } else if (r.k==WEIGHT) { // own glimpse: name+iteration+composed message
            for (auto& [name,w] : c.ruleWeights) if (w<r.lo||w>r.hi) e.push_back(name+" の重みは 0 以上 1000 以下");
        }
        i=r.next; // graduation forward
    }
}
int main(){
    Config bad; bad.fps=0; bad.spaceSize=50; bad.count=0; bad.maxSpeed=0; bad.maxAcceleration=-1;
    bad.sightRange=1000; bad.separationRange=2000; bad.ruleWeights={{"alignment",-1},{"separation",1001},{"cohesion",500}};
    std::vector<std::string> e; validate(bad,e); std::cout<<"errors="<<e.size()<<"\n";
    Config ok; ok.ruleWeights={{"cohesion",1}}; std::vector<std::string> e2; validate(ok,e2); std::cout<<"ok_errors="<<e2.size()<<"\n";
}

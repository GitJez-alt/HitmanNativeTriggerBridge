#include "EffectCodec.h"
#include <cassert>
#include <iostream>
int main() {
    bridge::Config c{2,3,6,8,10,2,3,6,3,0,0,3,0,3,0};
    bridge::Bytes b{};
    assert(bridge::command(c,false,b));
    assert(b[0]==3 && b[8]==0 && b[64]==2 && b[72]==3 && b[73]==6 && b[74]==8);
    assert(bridge::command(c,true,b));
    assert(b[64]==2 && b[72]==3 && b[73]==6 && b[74]==3);
    c[0]=3; c[4]=8;
    assert(bridge::command(c,false,b));
    assert(b[64]==3 && b[72]==3 && b[73]==8 && b[74]==8);
    c[0]=2; c[3]=10;
    assert(!bridge::command(c,false,b) && b==bridge::reset());
    c[0]=99;
    assert(!bridge::command(c,false,b) && b==bridge::reset());
    c[0]=2; c[3]=8;
    c[2]=3;
    assert(!bridge::command(c,false,b) && b==bridge::reset());
    std::cout << "Effect codec tests passed\n";
}

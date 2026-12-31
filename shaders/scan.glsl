// Padding lanes contribute zero and participate in every barrier.
shared uint scratch[128];
uint inclusive(uint value) {
    uint lane = gl_LocalInvocationIndex;
    scratch[lane] = value;
    barrier();
    for (uint step=1; step<128; step*=2) {
        uint increment = lane >= step ? scratch[lane-step] : 0;
        barrier();
        scratch[lane] += increment;
        barrier();
    }
    return scratch[lane];
}

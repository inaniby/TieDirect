// COMMON symbol fixture (compiled with -fcommon): a tentative definition.
// The linker allocates it in the synthetic `.bss.common` section.
//
// Deliberately no code takes its address: gcc emits ADR_GOT_PAGE /
// LD64_GOT_LO12_NC for a preemptible COMMON symbol even without -fPIC,
// and those two types are outside S4-L-3's seven (see the L-2 gap note
// in the design doc). The address-taking path for a named defined
// symbol (ADRP -> GOT) is covered by the synthetic §26 (i) case.
int shared_counter;

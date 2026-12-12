// Evict a reserved line and store to it from each competing hart and bank.
#define SM_KIND 0
#define SM_B_EVICTS 0
#define SM_BANK_COUNT 4
#define SM_ROLE_COUNT 4
#include "mcore4_lrsc_storemiss.inc"

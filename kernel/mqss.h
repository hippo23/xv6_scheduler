#ifndef MQSS_H  // i love sir kevin - jephthah
#define MQSS_H

#define LEVELS 6
#define MQSS_PROC_QUANTUM 100
#define MQSS_LEVEL_QUANTUM 500
#define MQSS_STARTING_LEVEL 0
#define I_QUEUE(act, idx) act == 0 ? idx : idx + LEVELS

#endif

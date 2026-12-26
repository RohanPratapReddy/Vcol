/* latency.h: how long operations take. 120 counters for each: 4 for every power of two from 1 us to about 1,000 s, changed with atomic adds. */
#ifndef VCOL_LOG_LATENCY_H
#define VCOL_LOG_LATENCY_H
#include "../logging.h"
#define VLOG_BUCKETS 120
int vlog_bucket(uint64_t ns);
uint64_t vlog_bucket_end(int k);                                       /* ns */
#endif

#import <Foundation/Foundation.h>
#pragma once
typedef NSObject *dispatch_semaphore_t;
typedef uint64_t dispatch_time_t;
#define DISPATCH_TIME_NOW 0
#define NSEC_PER_MSEC 1000000ull
dispatch_time_t dispatch_time(dispatch_time_t,int64_t);
dispatch_semaphore_t dispatch_semaphore_create(long);
long dispatch_semaphore_wait(dispatch_semaphore_t,dispatch_time_t);
long dispatch_semaphore_signal(dispatch_semaphore_t);
void dispatch_after(dispatch_time_t,dispatch_queue_t,dispatch_block_t);

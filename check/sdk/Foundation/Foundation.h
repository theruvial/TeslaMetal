/* Stand-ins only. Monterey syntax, no ABI, availability or link guarantees. */
#ifndef TVK_CHECK
#error Offline checker only
#endif
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef signed char BOOL;
typedef unsigned long NSUInteger;
typedef long NSInteger;
typedef double NSTimeInterval;
#define NSNotFound ((NSUInteger)__LONG_MAX__)
#define NSUIntegerMax (~0UL)
#define YES ((BOOL)1)
#define NO ((BOOL)0)
#define nil ((id)0)
#define Nil ((Class)0)
#define MAX(a,b) ((a)>(b)?(a):(b))
#define MIN(a,b) ((a)<(b)?(a):(b))
typedef struct { NSUInteger location,length; } NSRange;
#define NSMakeRange(a,b) ((NSRange){a,b})
@class NSString, NSMethodSignature, NSInvocation, NSError, NSArray;
@protocol NSObject
- (BOOL)respondsToSelector:(SEL)s;
- (BOOL)isKindOfClass:(Class)c;
- (BOOL)isEqual:(id)o;
- (BOOL)conformsToProtocol:(Protocol *)p;
- (Class)class;
@property(readonly,copy) NSString *description;
@end
@interface NSObject <NSObject>
+ (instancetype)alloc;
+ (instancetype)new;
+ (Class)class;
- (instancetype)init;
- (id)copy;
- (id)mutableCopy;
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s;
- (void)forwardInvocation:(NSInvocation *)i;
- (void)doesNotRecognizeSelector:(SEL)s;
@end
@interface NSMethodSignature : NSObject
+ (instancetype)signatureWithObjCTypes:(const char *)types;
@property(readonly) const char *methodReturnType;
@property(readonly) NSUInteger methodReturnLength,numberOfArguments;
- (const char *)getArgumentTypeAtIndex:(NSUInteger)i;
@end
@interface NSInvocation : NSObject
@property(readonly) SEL selector;
@property(readonly) NSMethodSignature *methodSignature;
- (void)setReturnValue:(void *)x;
- (void)getArgument:(void *)arg atIndex:(NSInteger)i;
@end
@protocol NSFastEnumeration
- (NSUInteger)countByEnumeratingWithState:(void *)state objects:(id __unsafe_unretained [])buffer count:(NSUInteger)count;
@end
@interface NSArray<__covariant T> : NSObject <NSFastEnumeration>
+ (instancetype)array;
+ (instancetype)arrayWithObjects:(const id [])objects count:(NSUInteger)n;
- (T)objectAtIndexedSubscript:(NSUInteger)i;
- (NSUInteger)indexOfObject:(T)o;
- (BOOL)containsObject:(T)o;
@property(readonly) T firstObject,lastObject;
@property(readonly) NSUInteger count;
- (NSArray *)arrayByAddingObject:(id)o;
- (instancetype)initWithArray:(NSArray *)a copyItems:(BOOL)c;
@end
@interface NSMutableArray<T> : NSArray<T>
+ (instancetype)arrayWithCapacity:(NSUInteger)n;
- (void)addObject:(T)o;
- (void)removeObjectAtIndex:(NSUInteger)i;
- (void)removeObjectIdenticalTo:(id)o;
- (void)removeAllObjects;
- (void)setObject:(T)obj atIndexedSubscript:(NSUInteger)i;
@end
@interface NSMutableSet<T> : NSObject <NSFastEnumeration>
+ (instancetype)set;
- (void)addObject:(T)o;
@end
@interface NSHashTable<T> : NSObject <NSFastEnumeration>
+ (instancetype)weakObjectsHashTable;
- (void)addObject:(T)o;
@end
@interface NSDictionary<K,V> : NSObject <NSFastEnumeration>
@property(readonly) NSUInteger count;
+ (instancetype)dictionaryWithObjects:(const id [])objects forKeys:(const id [])keys count:(NSUInteger)n;
- (V)objectForKeyedSubscript:(K)k;
@property(readonly) NSArray<K> *allKeys;
@end
@interface NSMutableDictionary<K,V> : NSDictionary<K,V>
- (void)removeAllObjects;
+ (instancetype)dictionary;
- (void)setObject:(V)o forKeyedSubscript:(K)k;
@end
@interface NSNumber : NSObject
+ (instancetype)numberWithInt:(int)x;
+ (instancetype)numberWithUnsignedInt:(unsigned)x;
+ (instancetype)numberWithUnsignedLong:(NSUInteger)x;
+ (instancetype)numberWithUnsignedInteger:(NSUInteger)x;
+ (instancetype)numberWithBool:(BOOL)x;
+ (instancetype)numberWithDouble:(double)x;
@property(readonly) unsigned int unsignedIntValue;
@end
@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char *)s;
+ (instancetype)stringWithFormat:(NSString *)fmt,... __attribute__((format(__NSString__,1,2)));
- (BOOL)isEqualToString:(NSString *)s;
- (NSString *)stringByAppendingPathComponent:(NSString *)s;
- (NSString *)stringByAppendingString:(NSString *)s;
- (BOOL)hasPrefix:(NSString *)s;
- (BOOL)hasSuffix:(NSString *)s;
@property(readonly) const char *UTF8String,*fileSystemRepresentation;
@property(readonly) NSUInteger length;
@property(readonly) NSString *stringByDeletingLastPathComponent;
@end
@interface NSURL : NSObject
+ (instancetype)fileURLWithPath:(NSString *)s;
@property(readonly) NSString *path;
@property(readonly) BOOL isFileURL;
@property(readonly) const char *fileSystemRepresentation;
@end
@interface NSData : NSObject
- (BOOL)writeToFile:(NSString *)path atomically:(BOOL)a;
+ (instancetype)dataWithContentsOfURL:(NSURL *)url;
+ (instancetype)dataWithContentsOfURL:(NSURL *)url options:(NSUInteger)opts error:(NSError **)err;
enum { NSDataReadingMappedIfSafe = 1 };
+ (instancetype)dataWithContentsOfFile:(NSString *)s;
+ (instancetype)dataWithBytes:(const void *)p length:(NSUInteger)n;
@property(readonly) const void *bytes;
@property(readonly) NSUInteger length;
@end
@interface NSMutableData : NSData
+ (instancetype)dataWithData:(NSData *)d; - (void)appendData:(NSData *)d;
+ (instancetype)dataWithLength:(NSUInteger)n;
@property(readonly) void *mutableBytes;
- (void)appendBytes:(const void *)p length:(NSUInteger)n;
+ (instancetype)data;
@end
@interface NSJSONSerialization : NSObject
+ (id)JSONObjectWithData:(NSData *)data options:(NSUInteger)opts error:(NSError **)err;
@end
@interface NSError : NSObject
+ (instancetype)errorWithDomain:(NSString *)domain code:(NSInteger)n userInfo:(NSDictionary *)info;
@property(readonly) NSString *localizedDescription;
@property(readonly) NSInteger code;
@end
@interface NSDate : NSObject
+ (instancetype)dateWithTimeIntervalSinceNow:(double)t;
@property(readonly,class) NSDate *distantPast;
@end
@interface NSLock : NSObject
- (void)lock; - (void)unlock;
@end
@interface NSCondition : NSObject
- (void)lock;
- (void)unlock;
- (BOOL)waitUntilDate:(NSDate *)d;
- (void)wait;
- (void)broadcast;
@end
@interface NSThread : NSObject
@property(readonly,class) NSThread *currentThread;
@property(readonly,class) BOOL isMainThread;
@end
@interface NSProcessInfo : NSObject
@property(readonly,class) NSProcessInfo *processInfo;
@property(readonly) NSArray<NSString *> *arguments;
@end
extern NSString *NSLocalizedDescriptionKey,*NSDefaultRunLoopMode;
NSString *NSStringFromSelector(SEL sel);
NSString *NSStringFromClass(Class cls);
void NSLog(NSString *fmt,...) __attribute__((format(__NSString__,1,2)));
typedef NSObject *dispatch_data_t;
typedef NSObject *dispatch_queue_t;
typedef void (^dispatch_block_t)(void);
typedef long dispatch_once_t;
#define DISPATCH_DATA_DESTRUCTOR_DEFAULT nil
#define DISPATCH_QUEUE_SERIAL NULL
#define DISPATCH_QUEUE_PRIORITY_DEFAULT 0
#define QOS_CLASS_DEFAULT 0x15
#define QOS_CLASS_UTILITY 0x11
dispatch_queue_t dispatch_get_main_queue(void);
dispatch_queue_t dispatch_get_global_queue(long,unsigned long);
typedef NSObject *dispatch_queue_attr_t;
#define QOS_CLASS_USER_INTERACTIVE 0x21
dispatch_queue_attr_t dispatch_queue_attr_make_with_qos_class(dispatch_queue_attr_t,unsigned,int);
dispatch_queue_t dispatch_queue_create(const char *,dispatch_queue_attr_t);
dispatch_data_t dispatch_data_create(const void *,size_t,dispatch_queue_t,dispatch_block_t);
dispatch_data_t dispatch_data_create_map(dispatch_data_t,const void **,size_t *);
size_t dispatch_data_get_size(dispatch_data_t);
void dispatch_once(dispatch_once_t *,dispatch_block_t);
void dispatch_async(dispatch_queue_t,dispatch_block_t);
void dispatch_sync(dispatch_queue_t,dispatch_block_t);
void dispatch_after(uint64_t,dispatch_queue_t,dispatch_block_t);

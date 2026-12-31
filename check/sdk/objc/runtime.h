#import <Foundation/Foundation.h>
const char *sel_getName(SEL);
const char *class_getName(Class);
Class object_getClass(id);
struct objc_method_description { SEL name; char *types; };
struct objc_method_description protocol_getMethodDescription(Protocol *, SEL, BOOL, BOOL);
Protocol *__unsafe_unretained *class_copyProtocolList(Class,unsigned *);
Protocol *__unsafe_unretained *protocol_copyProtocolList(Protocol *,unsigned *);
Class class_getSuperclass(Class);
SEL sel_registerName(const char *);
enum { OBJC_ASSOCIATION_RETAIN=01401 };
void objc_setAssociatedObject(id,const void *,id,uintptr_t);
id objc_getAssociatedObject(id,const void *);

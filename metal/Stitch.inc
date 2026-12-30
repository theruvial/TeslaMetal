// SPDX-License-Identifier: MIT
// MTLStitchedLibraryDescriptor, from Apple's public documentation: the translator makes each graph a
// visible function. Core Image uses this. Part of linked functions, so off without tvklink=1.
// The functions a graph calls are not copied into it: linkRows links them with the stitched one.

// A node's class is all that is said about one that is unknown.
static id unknownStitch(NSError **error,const char *what,id object){
    return refuse(error,[NSString stringWithFormat:@"function stitching: unknown %s %@",what,NSStringFromClass([object class])]);
}
// Append `n` and give its index. One node object is one node, however many use it.
static NSUInteger stitchNode(NSMutableArray *nodes,id n){
    NSUInteger i=sameObject(nodes,n);
    if(i!=NSNotFound)return i;
    [nodes addObject:n];
    return nodes.count-1;
}
// Fill `out` from `g`. `held` keeps the arrays it points into; `key` takes what tells graphs apart.
static BOOL stitchGraph(MTLFunctionStitchingGraph *g,NSDictionary *names,TVKStitchGraph *out,
                        NSMutableArray *held,NSMutableData *key,NSError **error){
    for(id a in g.attributes)if(![a isKindOfClass:[MTLFunctionStitchingAttributeAlwaysInline class]]){
        // Everything is inlined here, so that one attribute needs nothing done.
        unknownStitch(error,"attribute",a);return NO;
    }
    NSMutableArray *nodes=[NSMutableArray array];
    for(id n in g.nodes)stitchNode(nodes,n);
    int64_t output=-1;
    if(g.outputNode)output=(int64_t)stitchNode(nodes,g.outputNode);
    NSMutableData *rows=[NSMutableData data];[held addObject:rows];
    // The list grows while it is read: nodes reached only through another one are added.
    for(NSUInteger i=0;i<nodes.count;i++){
        MTLFunctionStitchingFunctionNode *n=nodes[i];
        if(nodes.count>1024||![n isKindOfClass:[MTLFunctionStitchingFunctionNode class]]){
            unknownStitch(error,"function node",n);return NO;
        }
        NSMutableData *args=[NSMutableData data],*after=[NSMutableData data];
        for(id a in n.arguments){
            TVKStitchArg row={0,0};
            if([a isKindOfClass:[MTLFunctionStitchingInputNode class]]){
                NSUInteger at=((MTLFunctionStitchingInputNode *)a).argumentIndex;
                if(at>=1024){refuse(error,@"function stitching: argument index out of range");return NO;}
                row.index=(uint32_t)at;
            }else if([a isKindOfClass:[MTLFunctionStitchingFunctionNode class]]){
                row=(TVKStitchArg){1,(uint32_t)stitchNode(nodes,a)};
            }else{unknownStitch(error,"argument node",a);return NO;}
            [args appendBytes:&row length:sizeof row];
        }
        for(id d in n.controlDependencies){
            uint32_t at=(uint32_t)stitchNode(nodes,d);
            [after appendBytes:&at length:sizeof at];
        }
        // A function made under another name is called by that name; the translator knows its own.
        NSString *symbol=n.name?names[n.name]:nil;
        if(!symbol){
            refuse(error,[NSString stringWithFormat:@"function stitching: function %@ is missing",n.name]);return NO;
        }
        NSData *cname=[NSData dataWithBytes:symbol.UTF8String length:strlen(symbol.UTF8String)+1];
        [held addObject:cname];[held addObject:args];[held addObject:after];
        TVKStitchNode row={.function=cname.bytes,.args=args.bytes,.nargs=args.length/sizeof(TVKStitchArg),
            .after=after.bytes,.nafter=after.length/sizeof(uint32_t)};
        [rows appendBytes:&row length:sizeof row];
        uint64_t counts[2]={row.nargs,row.nafter};
        [key appendBytes:cname.bytes length:cname.length];[key appendBytes:counts length:sizeof counts];
        [key appendBytes:args.bytes length:args.length];[key appendBytes:after.bytes length:after.length];
    }
    const char *name=g.functionName.UTF8String;
    if(!name){refuse(error,@"function stitching: a graph has no function name");return NO;}
    NSData *cname=[NSData dataWithBytes:name length:strlen(name)+1];[held addObject:cname];
    *out=(TVKStitchGraph){.name=cname.bytes,.nodes=rows.bytes,.count=nodes.count,.output=output};
    [key appendBytes:cname.bytes length:cname.length];[key appendBytes:&output length:sizeof output];
    return YES;
}
static TVLibrary *stitchedLibrary(MTLStitchedLibraryDescriptor *d,NSError **error){
    if(d.functionGraphs.count>1024||d.functions.count>256)
        return refuse(error,@"function stitching: too many graphs or functions");
    NSMutableData *functions=[NSMutableData data],*graphs=[NSMutableData data],*key=[NSMutableData data];
    NSMutableArray *calls=[NSMutableArray array],*held=[NSMutableArray array];
    NSMutableDictionary *names=[NSMutableDictionary dictionary];
    for(id each in d.functions){
        TVFunction *f=each;
        if(![f isKindOfClass:[TVFunction class]]||tvk_m2v_function(f->library->lib,f->index)->stage!=5)
            return refuse(error,@"function stitching: a function must be a TVK visible function");
        if(sameObject(calls,f)!=NSNotFound)continue;
        NSString *symbol=[NSString stringWithUTF8String:tvk_m2v_function(f->library->lib,f->index)->name];
        names[f.name]=symbol;
        [calls addObject:f];
        TVKStitchFn row={.lib=f->library->lib,.index=f->index};
        [functions appendBytes:&row length:sizeof row];
        [key appendBytes:&f->library->hash length:sizeof(Digest)];
        [key appendBytes:&f->index length:sizeof f->index];
    }
    for(MTLFunctionStitchingGraph *g in d.functionGraphs){
        TVKStitchGraph row;
        if(![g isKindOfClass:[MTLFunctionStitchingGraph class]])return unknownStitch(error,"graph",g);
        if(!stitchGraph(g,names,&row,held,key,error))return nil;
        [graphs appendBytes:&row length:sizeof row];
    }
    char why[1024]={0};
    TVKLib *lib=tvk_m2v_stitch(functions.bytes,calls.count,graphs.bytes,graphs.length/sizeof(TVKStitchGraph),why);
    if(!lib)return refuse(error,[NSString stringWithUTF8String:why]);
    TVLibrary *l=[TVLibrary new];l->lib=lib;l->hash=digest(key.bytes,key.length);l->calls=calls;return l;
}

/* Fence on acquire and again on submit. No implicit queue ordering or
 * compositor lifetime inferred from the host's frame rate. */
static void wait_and_reset(void)
{
    VK(WaitForFences,dev,1,&fence,VK_TRUE,5000000000ull);
    VK(ResetFences,dev,1,&fence);
}

static void frame(double startTime)
{
    double before=CACurrentMediaTime();
    uint32_t index;
    VkResult acq=vkAcquireNextImageKHR(dev,t.swap,5000000000ull,VK_NULL_HANDLE,fence,&index);
    if (acq==VK_ERROR_OUT_OF_DATE_KHR) { discard(); return; }
    if (acq!=VK_SUCCESS && acq!=VK_SUBOPTIMAL_KHR) fail("vkAcquireNextImageKHR",acq,__LINE__);
    wait_and_reset();

    REQUIRE(index<t.count,"acquired image index");
    unsigned w=t.size.width,h=t.size.height;
    struct buffer readback={0};
    if (opt.capture) readback=buffer_new(w*h*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    double a=CACurrentMediaTime();
    camera(ubo.map,w,h,(float)(a-startTime));
    VkCommandBuffer cmd=begin();
    vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=t.pass,.framebuffer=t.fb,
        .renderArea={{0,0},t.size},.clearValueCount=2,.pClearValues=(VkClearValue[]){
            {.color.float32={.035f,.055f,.11f,1}},{.depthStencil={1,0}}}
    },VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,t.draw);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,NULL);
    vkCmdBindVertexBuffers(cmd,0,1,&vb.b,&(VkDeviceSize){0});
    vkCmdBindIndexBuffer(cmd,ib.b,0,VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd,36,1,0,0,0);
    vkCmdEndRenderPass(cmd);

    VkImageMemoryBarrier barrier={
        .sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.image=t.images[index],
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,0,NULL,0,NULL,1,&barrier);
    VkImageSubresourceLayers sub={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    if (present_quad) present_quad_blit(cmd,t.rt[0],t.images[index],w,h);
    else vkCmdCopyImage(cmd,t.rt[0],VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,t.images[index],
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&(VkImageCopy){
            .srcSubresource=sub,.dstSubresource=sub,.extent={w,h,1}});
    if (opt.capture) {
        vkCmdCopyImageToBuffer(cmd,t.rt[0],VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.b,1,
            &(VkBufferImageCopy){.imageSubresource=sub,.imageExtent={w,h,1}});
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0,1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT},
            0,NULL,0,NULL);
    }
    barrier.oldLayout=barrier.newLayout;
    barrier.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=0;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0,0,NULL,0,NULL,1,&barrier);
    VK(EndCommandBuffer,cmd);
    double b=CACurrentMediaTime();
    VK(QueueSubmit,queue,1,&(VkSubmitInfo){
        .sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd},fence);
    double c=CACurrentMediaTime();
    wait_and_reset();
    double d=CACurrentMediaTime();
    VkResult r=vkQueuePresentKHR(queue,&(VkPresentInfoKHR){
        .sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,.swapchainCount=1,
        .pSwapchains=&t.swap,.pImageIndices=&index});
    double e=CACurrentMediaTime();
    uint64_t ns[5];
    int sampled=read(timing[0],ns,sizeof ns);
    vkFreeCommandBuffers(dev,pool,1,&cmd);
    if (r!=VK_SUCCESS && r!=VK_SUBOPTIMAL_KHR && r!=VK_ERROR_OUT_OF_DATE_KHR)
        fail("vkQueuePresentKHR",r,__LINE__);
    if (r!=VK_ERROR_OUT_OF_DATE_KHR) {
        stats.frames++;
        stats.total+=e-before;
        stats.worst=fmax(stats.worst,e-before);
        stats.record+=b-a;
        stats.submit+=c-b;
        stats.wait+=d-c;
        stats.present_total+=e-d;
        if (sampled==sizeof ns) {
            stats.detail_samples++;
            stats.prepare+=ns[2]*1e-9;
            stats.pace+=ns[3]*1e-9;
            stats.commit+=ns[4]*1e-9;
        }
        if (sampled==sizeof ns || sampled==2*sizeof(*ns)) {
            stats.samples++;
            stats.copy+=ns[0]*1e-9;
            stats.present+=ns[1]*1e-9;
        } else stats.present+=e-d;
        if (opt.capture) {
            FILE *f=fopen(opt.capture,"wbx");
            REQUIRE(f && fwrite(readback.map,4,w*h,f)==w*h && !fclose(f),"save capture");
            opt.capture=NULL;
        }
    }
    if (readback.b) buffer_free(readback);
    if (r!=VK_SUCCESS || acq==VK_SUBOPTIMAL_KHR) discard();
}

int main(int argc,char **argv)
{
    @autoreleasepool {
        REQUIRE(options(&opt,argc,argv),"usage tvk-live [--seconds N] [--size WxH] [--capture FILE] [--fps N] [--resize-test] [--soak]");
        stats.fps_limit=opt.fps;
        REQUIRE(geteuid()==0,"use sudo in logged-in GUI session");
        /* Optional ICD instrumentation. The nonblocking reader also permits
         * an uninstrumented implementation, reported as zero copy samples. */
        REQUIRE(!pipe(timing) && fcntl(timing[0],F_SETFL,O_NONBLOCK)>=0,"timing pipe");
        char number[24];
        snprintf(number,sizeof number,"%d",timing[1]);
        REQUIRE(!setenv("TVK_TIMING_FD",number,1) &&
                !setenv("TVK_TIMING_V2_FD",number,1),"timing environment");

        NSApplication *app=[NSApplication sharedApplication];
        REQUIRE([app setActivationPolicy:NSApplicationActivationPolicyRegular],"GUI activation");
        [app finishLaunching];
        NSRect rect=NSMakeRect(0,0,opt.w,opt.h);
        NSWindow *window=[[NSWindow alloc] initWithContentRect:rect
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        NSView *view=[[NSView alloc] initWithFrame:rect];
        CALayer *layer=[CALayer layer];
        REQUIRE(window && view && layer,"window");
        window.releasedWhenClosed=NO;
        window.title=@"TVKGPU   /   Vulkan cube";
        window.contentView=view;
        layer.frame=view.bounds;
        view.layer=layer;
        view.wantsLayer=YES;
        [window center];
        [window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        [CATransaction flush];
        REQUIRE(window.isVisible,"logged-in desktop required");
        start();
        VK(CreateMacOSSurfaceMVK,instance,&(VkMacOSSurfaceCreateInfoMVK){
            .sType=VK_STRUCTURE_TYPE_MACOS_SURFACE_CREATE_INFO_MVK,
            .pView=(__bridge const void *)view},NULL,&surface);
        VkBool32 supported;
        VK(GetPhysicalDeviceSurfaceSupportKHR,pd,0,surface,&supported);
        REQUIRE(supported,"present queue");
        resources();
        present_choose();
        resize();
        stats.initial=resident();
        double epoch=CACurrentMediaTime(), due=epoch, sample=10;
        /* AppKit runs its own loop while a window edge is dragged, and the loop
         * below stands still. Draw from a timer meanwhile: a drag is the hardest
         * test of swapchain replacement (paused drags hid it, 2026-12-28). */
        NSTimer *drag=[NSTimer timerWithTimeInterval:1.0/60 repeats:YES block:^(NSTimer *timer) {
            (void)timer;
            /* A new size makes frame() drop the swapchain without showing
             * anything. Rebuild and draw in the same tick, or the window is
             * blank every other tick. */
            unsigned prior=stats.frames;
            for (int i=0;i<2 && stats.frames==prior && window.isVisible;i++)
                if (t.swap || resize()) frame(epoch);
            stats.dragged+=stats.frames-prior;
        }];
        [[NSRunLoop currentRunLoop] addTimer:drag forMode:NSEventTrackingRunLoopMode];
        while (window.isVisible) {
            @autoreleasepool {
                double now=CACurrentMediaTime();
                if (opt.soak && sample_due(now-epoch,&sample)) {
                    printf("{\"soak_s\":%.3f,\"frames\":%u,\"rss_start\":%llu,\"rss_bytes\":%llu}\n",
                           now-epoch,stats.frames,stats.initial,resident());
                    fflush(stdout);
                }
                if (now-epoch>=opt.seconds) break;
                for (int i=0;i<32 && window.isVisible;i++) {
                    NSEvent *event=[app nextEventMatchingMask:NSEventMaskAny
                        untilDate:[NSDate dateWithTimeIntervalSinceNow:0]
                        inMode:NSDefaultRunLoopMode dequeue:YES];
                    if (!event) break;
                    [app sendEvent:event];
                }
                [app updateWindows];
                if (!window.isVisible) break;
                now=CACurrentMediaTime();
                if (now<due) {
                    /* Keep pumping AppKit even at one frame per second. */
                    usleep((unsigned)fmin(10000,(due-now)*1e6+1));
                    stats.throttle+=CACurrentMediaTime()-now;
                    continue;
                }
                int checking=opt.resize && stats.frames && stats.resizes<N_RESIZES;
                if (checking) {
                    struct dimensions size=script[stats.resizes];
                    if (t.size.width==size.w && t.size.height==size.h)
                        size=(struct dimensions){480,320};
                    [window setContentSize:NSMakeSize(size.w,size.h)];
                    [app updateWindows];
                    [CATransaction flush];
                    REQUIRE(resize() && t.size.width==size.w && t.size.height==size.h,
                            "scripted swapchain extent");
                }
                unsigned prior=stats.frames;
                if (t.swap || resize()) frame(epoch);
                else usleep(10000);
                if (checking) {
                    REQUIRE(t.swap && stats.frames==prior+1,"scripted present");
                    stats.resizes++;
                    printf("{\"resize\":%u,\"width\":%u,\"height\":%u,\"images\":%u,\"frame\":%u}\n",
                           stats.resizes,t.size.width,t.size.height,t.count,stats.frames);
                    fflush(stdout);
                }
                now=CACurrentMediaTime();
                due=next_frame(due,now,opt.fps);
            }
        }
        [drag invalidate];
        stats.elapsed=CACurrentMediaTime()-epoch;
        REQUIRE(!opt.resize || stats.resizes==N_RESIZES,"resize test incomplete");
        REQUIRE(!opt.capture,"no frame captured");
        stats.final=resident();
        discard();
        vkDestroyDescriptorPool(dev,descriptors,NULL);
        vkDestroyPipelineLayout(dev,layout,NULL);
        vkDestroyDescriptorSetLayout(dev,bindings,NULL);
        buffer_free(ubo);
        buffer_free(ib);
        vkDestroyBuffer(dev,vb.b,NULL);
        vkFreeMemory(dev,vb.mem,NULL);
        vkDestroyFence(dev,fence,NULL);
        vkDestroyCommandPool(dev,pool,NULL);
        vkDestroySurfaceKHR(instance,surface,NULL);
        vkDestroyDevice(dev,NULL);
        vkDestroyInstance(instance,NULL);
        [window orderOut:nil];
        close(timing[0]);
        close(timing[1]);
        report(NULL,0,0);
        return 0;
    }
}

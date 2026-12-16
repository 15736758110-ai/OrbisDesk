/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* ESCALADO host check (docs/SCALING.md): native/hw_sink_gpu/screen.frag as the sink builds it (plain, and with
 * FILTERS), drawn on a host Vulkan device (Mesa's lavapipe) with one image layer read by its buffer address, as
 * hw_sink_gpu.c pw_sink_gpu_draw_layers sets it up. Checks:
 *   nearest:  the FILTERS build with the scaler at 0 draws exactly what the plain build draws;
 *   identity: at 1:1, bilinear and FSR give back the source;
 *   gradient: a smooth ramp upscaled 4x stays within a level or two of the true ramp (bilinear and FSR);
 *   edge:     a hard edge upscaled 4x: FSR stays within the edge's two colours (deringing) and is steeper than
 *             bilinear; FSR+ (RCAS) has more contrast than FSR on texture, and stays within 0..255;
 *   layer:    an image layer that covers part of the desktop: outside it the output is unchanged (clamped taps).
 * Host reference behaviour only: it says nothing about the PS4 GPU (FLAT, timing), which hw_sink_gpu.c checks
 * there. Run by tests/test_scaler_host.py. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "screen_vert.h"
#include "screen_frag.h"
#include "screen_frag_filter.h"

enum {MAX_LAYERS=65,SRC_MAX=512*512,OUT_MAX=1280*720};
struct buffer {VkBuffer buffer;VkDeviceMemory memory;void *data;};
static VkDevice device;
static VkPhysicalDevice gpu;
static VkQueue queue;
static uint32_t family;
static VkRenderPass pass;
static VkPipelineLayout layout;
static VkDescriptorSet set;
static VkCommandBuffer cmd;
static struct buffer pool,layers,source,readback;
static VkDeviceAddress source_address;
static int failures;

#define CHECK(call) do { VkResult r_=(call); if(r_!=VK_SUCCESS) {fprintf(stderr,"FAIL %s = %d\n",#call,(int)r_);exit(2);} } while(0)

static uint32_t memory_type(uint32_t bits,VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties props;vkGetPhysicalDeviceMemoryProperties(gpu,&props);
    for(uint32_t t=0;t<props.memoryTypeCount;t++)
        if((bits>>t&1) && (props.memoryTypes[t].propertyFlags&want)==want) return t;
    fprintf(stderr,"FAIL no memory type\n");exit(2);
}
static struct buffer make_buffer(VkDeviceSize bytes,VkBufferUsageFlags usage)
{
    struct buffer b;
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,.usage=usage};
    CHECK(vkCreateBuffer(device,&info,NULL,&b.buffer));
    VkMemoryRequirements req;vkGetBufferMemoryRequirements(device,b.buffer,&req);
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&flags,.allocationSize=req.size,
        .memoryTypeIndex=memory_type(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    CHECK(vkAllocateMemory(device,&alloc,NULL,&b.memory));
    CHECK(vkBindBufferMemory(device,b.buffer,b.memory,0));
    CHECK(vkMapMemory(device,b.memory,0,VK_WHOLE_SIZE,0,&b.data));
    memset(b.data,0,bytes);
    return b;
}
static VkPipeline make_pipeline(const uint32_t *frag,size_t size)
{
    VkShaderModule vs,fs;
    VkShaderModuleCreateInfo module={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof(screen_vert),.pCode=screen_vert};
    CHECK(vkCreateShaderModule(device,&module,NULL,&vs));
    module.codeSize=size;module.pCode=frag;
    CHECK(vkCreateShaderModule(device,&module,NULL,&fs));
    VkPipelineShaderStageCreateInfo stages[2]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.module=vs,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=fs,.pName="main"}};
    VkPipelineVertexInputStateCreateInfo vertex={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                     .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo viewport={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,.scissorCount=1};
    VkPipelineRasterizationStateCreateInfo raster={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                   .polygonMode=VK_POLYGON_MODE_FILL,.cullMode=VK_CULL_MODE_NONE,.lineWidth=1.0f};
    VkPipelineMultisampleStateCreateInfo multisample={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                      .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend={.colorWriteMask=0xf};
    VkPipelineColorBlendStateCreateInfo blending={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount=1,.pAttachments=&blend};
    VkDynamicState dynamic[2]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamics={.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                               .dynamicStateCount=2,.pDynamicStates=dynamic};
    VkGraphicsPipelineCreateInfo info={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.stageCount=2,.pStages=stages,
        .pVertexInputState=&vertex,.pInputAssemblyState=&assembly,.pViewportState=&viewport,.pRasterizationState=&raster,
        .pMultisampleState=&multisample,.pColorBlendState=&blending,.pDynamicState=&dynamics,.layout=layout,.renderPass=pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&info,NULL,&pipeline));
    return pipeline;
}
static void setup(void)
{
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_2};
    VkInstanceCreateInfo instance_info={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;CHECK(vkCreateInstance(&instance_info,NULL,&instance));
    uint32_t count=1;vkEnumeratePhysicalDevices(instance,&count,&gpu);
    if(!count) {fprintf(stderr,"SKIP: no Vulkan device\n");exit(0);}
    VkPhysicalDeviceProperties props;vkGetPhysicalDeviceProperties(gpu,&props);
    printf("device: %s\n",props.deviceName);
    uint32_t families=8;VkQueueFamilyProperties qf[8];vkGetPhysicalDeviceQueueFamilyProperties(gpu,&families,qf);
    for(family=0;family<families && !(qf[family].queueFlags&VK_QUEUE_GRAPHICS_BIT);family++);
    float priority=1;
    VkDeviceQueueCreateInfo queue_info={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,
                                        .queueCount=1,.pQueuePriorities=&priority};
    VkPhysicalDeviceVulkan12Features v12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.bufferDeviceAddress=VK_TRUE};
    VkPhysicalDeviceFeatures2 features={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&v12,
                                        .features={.shaderInt64=VK_TRUE}};
    VkDeviceCreateInfo device_info={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&features,.queueCreateInfoCount=1,
                                    .pQueueCreateInfos=&queue_info};
    CHECK(vkCreateDevice(gpu,&device_info,NULL,&device));
    vkGetDeviceQueue(device,family,0,&queue);

    pool=make_buffer(4096,VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    layers=make_buffer(MAX_LAYERS*48,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    source=make_buffer(SRC_MAX*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    readback=make_buffer(OUT_MAX*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkBufferDeviceAddressInfo address={.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=source.buffer};
    source_address=vkGetBufferDeviceAddress(device,&address);

    VkDescriptorSetLayoutBinding bindings[2]={
        {0,VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL},
        {1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL}};
    VkDescriptorSetLayoutCreateInfo set_info={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=2,.pBindings=bindings};
    VkDescriptorSetLayout set_layout;CHECK(vkCreateDescriptorSetLayout(device,&set_info,NULL,&set_layout));
    VkDescriptorPoolSize sizes[2]={{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,1},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1}};
    VkDescriptorPoolCreateInfo dpool_info={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=2,.pPoolSizes=sizes};
    VkDescriptorPool dpool;CHECK(vkCreateDescriptorPool(device,&dpool_info,NULL,&dpool));
    VkDescriptorSetAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=dpool,
                                       .descriptorSetCount=1,.pSetLayouts=&set_layout};
    CHECK(vkAllocateDescriptorSets(device,&alloc,&set));
    VkBufferViewCreateInfo view_info={.sType=VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,.buffer=pool.buffer,
                                      .format=VK_FORMAT_R32_UINT,.range=VK_WHOLE_SIZE};
    VkBufferView view;CHECK(vkCreateBufferView(device,&view_info,NULL,&view));
    VkDescriptorBufferInfo layer_info={layers.buffer,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2]={
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=0,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,.pTexelBufferView=&view},
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=1,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&layer_info}};
    vkUpdateDescriptorSets(device,2,writes,0,NULL);
    VkPushConstantRange range={VK_SHADER_STAGE_FRAGMENT_BIT,0,10*sizeof(int32_t)};  /* as hw_sink_gpu.c */
    VkPipelineLayoutCreateInfo layout_info={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,
                                            .pSetLayouts=&set_layout,.pushConstantRangeCount=1,.pPushConstantRanges=&range};
    CHECK(vkCreatePipelineLayout(device,&layout_info,NULL,&layout));
    VkAttachmentDescription attachment={.format=VK_FORMAT_R8G8B8A8_UNORM,.samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference ref={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,.colorAttachmentCount=1,.pColorAttachments=&ref};
    VkRenderPassCreateInfo pass_info={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,.attachmentCount=1,.pAttachments=&attachment,
                                      .subpassCount=1,.pSubpasses=&subpass};
    CHECK(vkCreateRenderPass(device,&pass_info,NULL,&pass));
    VkCommandPoolCreateInfo cpool_info={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                        .flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,.queueFamilyIndex=family};
    VkCommandPool cpool;CHECK(vkCreateCommandPool(device,&cpool_info,NULL,&cpool));
    VkCommandBufferAllocateInfo cmd_info={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=cpool,
                                          .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(device,&cmd_info,&cmd));
}

/* one image layer at rect (desktop pixels) showing the source (sw x sh words, R,G,B,A in memory when rgba) */
static void set_layer(int left,int top,int right,int bottom,int sw,int sh,int rgba)
{
    int32_t *d=layers.data;
    memset(d,0,MAX_LAYERS*48);
    d[0]=left;d[1]=top;d[2]=right;d[3]=bottom;
    d[4]=0;d[5]=sw;d[6]=1|(rgba?2:0);d[7]=0;
    d[8]=(int32_t)(uint32_t)source_address;d[9]=(int32_t)(uint32_t)(source_address>>32);d[10]=sw;d[11]=sh;
}
/* draws an out_w x out_h output of a desk_w x desk_h desktop scaled to the whole output; returns the B,G,R,A words */
static const uint32_t *draw(VkPipeline pipeline,int out_w,int out_h,int desk_w,int desk_h,int scaler)
{
    VkImageCreateInfo image_info={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=VK_FORMAT_R8G8B8A8_UNORM,.extent={(uint32_t)out_w,(uint32_t)out_h,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;CHECK(vkCreateImage(device,&image_info,NULL,&image));
    VkMemoryRequirements req;vkGetImageMemoryRequirements(device,image,&req);
    VkMemoryAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,
                                .memoryTypeIndex=memory_type(req.memoryTypeBits,0)};
    VkDeviceMemory memory;CHECK(vkAllocateMemory(device,&alloc,NULL,&memory));
    CHECK(vkBindImageMemory(device,image,memory,0));
    VkImageViewCreateInfo view_info={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=image,.viewType=VK_IMAGE_VIEW_TYPE_2D,
        .format=VK_FORMAT_R8G8B8A8_UNORM,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    VkImageView view;CHECK(vkCreateImageView(device,&view_info,NULL,&view));
    VkFramebufferCreateInfo fb_info={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=pass,.attachmentCount=1,
                                     .pAttachments=&view,.width=(uint32_t)out_w,.height=(uint32_t)out_h,.layers=1};
    VkFramebuffer framebuffer;CHECK(vkCreateFramebuffer(device,&fb_info,NULL,&framebuffer));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkResetCommandBuffer(cmd,0));CHECK(vkBeginCommandBuffer(cmd,&begin));
    VkRenderPassBeginInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=pass,.framebuffer=framebuffer,
                              .renderArea={{0,0},{(uint32_t)out_w,(uint32_t)out_h}}};
    vkCmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,NULL);
    VkViewport viewport={0,0,(float)out_w,(float)out_h,0,1};VkRect2D scissor={{0,0},{(uint32_t)out_w,(uint32_t)out_h}};
    vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);
    int32_t push[10]={desk_w,desk_h,1,0,0,out_w,out_h,-1000,-1000,scaler};
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(push),push);
    vkCmdDraw(cmd,3,1,0,0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={(uint32_t)out_w,(uint32_t)out_h,1}};
    vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,1,&copy);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE));CHECK(vkQueueWaitIdle(queue));
    vkDestroyFramebuffer(device,framebuffer,NULL);vkDestroyImageView(device,view,NULL);
    vkDestroyImage(device,image,NULL);vkFreeMemory(device,memory,NULL);
    return readback.data;
}

static int channel(uint32_t word,int c) {return (int)((word>>(8*c))&0xff);}
static void expect(int ok,const char *what)
{
    printf("%s %s\n",ok?"ok  ":"FAIL",what);
    if(!ok) failures++;
}
static uint32_t grey(int v) {v=v<0?0:v>255?255:v;return (uint32_t)v*0x010101u|0xff000000u;}

int main(void)
{
    setup();
    VkPipeline plain=make_pipeline(screen_frag,sizeof(screen_frag)),filters=make_pipeline(screen_frag_filter,sizeof(screen_frag_filter));
    uint32_t *src=source.data;
    static uint32_t a[OUT_MAX],b[OUT_MAX];
    enum {SW=160,SH=90};
    /* textured source: value noise, colour */
    for(int y=0;y<SH;y++) for(int x=0;x<SW;x++) {
        uint32_t h=(uint32_t)x*0x9e3779b1u^(uint32_t)y*0x85ebca77u;h^=h>>15;h*=0x2c1b3c6du;h^=h>>13;
        src[y*SW+x]=(h&0xffffffu)|0xff000000u;
    }
    set_layer(0,0,SW,SH,SW,SH,0);

    /* nearest: the FILTERS build at 0 is the plain build */
    memcpy(a,draw(plain,640,360,SW,SH,0),640*360*4);
    memcpy(b,draw(filters,640,360,SW,SH,0),640*360*4);
    expect(!memcmp(a,b,640*360*4),"nearest: FILTERS build with scaler 0 equals the plain build (4x up)");
    set_layer(0,0,SW,SH,SW,SH,1);
    memcpy(a,draw(plain,640,360,SW,SH,0),640*360*4);
    memcpy(b,draw(filters,640,360,SW,SH,0),640*360*4);
    expect(!memcmp(a,b,640*360*4),"nearest: same with R,G,B,A words");
    set_layer(0,0,SW,SH,SW,SH,0);

    /* identity at 1:1 */
    for(int mode=1;mode<=2;mode++) {
        const uint32_t *o=draw(filters,SW,SH,SW,SH,mode);
        int worst=0;
        for(int i=0;i<SW*SH;i++) for(int c=0;c<3;c++) {int d=abs(channel(o[i],c)-channel(src[i],c));if(d>worst) worst=d;}
        char what[96];snprintf(what,sizeof(what),"identity: scaler %d at 1:1 gives the source back (worst %d)",mode,worst);
        expect(worst<=1,what);
    }

    /* gradient: a horizontal ramp 0..255 over the source, upscaled 4x */
    for(int y=0;y<SH;y++) for(int x=0;x<SW;x++) src[y*SW+x]=grey((int)lround(x*255.0/(SW-1)));
    for(int mode=1;mode<=2;mode++) {
        const uint32_t *o=draw(filters,640,360,SW,SH,mode);
        int worst=0;
        for(int y=0;y<360;y++) for(int x=8;x<640-8;x++) {
            double sx=(x+0.5)*SW/640.0-0.5,truth=sx*255.0/(SW-1);
            int d=abs(channel(o[y*640+x],1)-(int)lround(truth));if(d>worst) worst=d;
        }
        char what[96];snprintf(what,sizeof(what),"gradient: scaler %d follows the ramp at 4x (worst %d)",mode,worst);
        expect(worst<=2,what);
    }

    /* edge: dark left half, light right half */
    for(int y=0;y<SH;y++) for(int x=0;x<SW;x++) src[y*SW+x]=grey(x<SW/2?40:200);
    int ramp[4]={0},low=255,high=0;
    for(int mode=1;mode<=3;mode++) {
        const uint32_t *o=draw(filters,640,360,SW,SH,mode);
        int row=180*640,count=0,lo=255,hi=0;
        for(int x=0;x<640;x++) {
            int v=channel(o[row+x],1);
            if(v>44 && v<196) count++;
            if(v<lo) lo=v;
            if(v>hi) hi=v;
        }
        ramp[mode]=count;
        if(mode==2) {low=lo;high=hi;}
        printf("     edge: scaler %d: %d pixels between the colours, range %d..%d\n",mode,count,lo,hi);
    }
    expect(low>=39 && high<=201,"edge: FSR stays within the edge's colours (deringing)");
    expect(ramp[2]<ramp[1],"edge: FSR is steeper than bilinear");

    /* texture: FSR+ adds contrast over FSR */
    for(int y=0;y<SH;y++) for(int x=0;x<SW;x++) {
        uint32_t h=(uint32_t)(x/2)*0x9e3779b1u^(uint32_t)(y/2)*0x85ebca77u;h^=h>>15;h*=0x2c1b3c6du;h^=h>>13;
        src[y*SW+x]=grey(60+(int)(h&0x7f));
    }
    double spread[4]={0};
    for(int mode=2;mode<=3;mode++) {
        const uint32_t *o=draw(filters,640,360,SW,SH,mode);
        double sum=0,sum2=0;int n=0,bad=0;
        for(int i=0;i<640*360;i++) {
            int v=channel(o[i],1);sum+=v;sum2+=(double)v*v;n++;
            if(channel(o[i],3)!=255) bad++;
        }
        spread[mode]=sqrt(sum2/n-(sum/n)*(sum/n));
        printf("     texture: scaler %d: standard deviation %.2f\n",mode,spread[mode]);
        expect(!bad,mode==2?"texture: FSR output opaque":"texture: FSR+ output opaque");
    }
    expect(spread[3]>spread[2],"texture: FSR+ has more contrast than FSR");

    /* layer: an image layer over part of the desktop; the desktop around it stays black (no layer under it) */
    for(int i=0;i<SW*SH;i++) src[i]=grey(250);
    set_layer(40,20,40+SW,20+SH,SW,SH,0);
    for(int mode=0;mode<=3;mode++) {
        const uint32_t *o=draw(filters,480,270,240,135,mode);
        int outside=0,inside=0;
        for(int y=0;y<270;y++) for(int x=0;x<480;x++) {
            int dx=x*240/480,dy=y*135/270,in=dx>=40 && dy>=20 && dx<40+SW && dy<20+SH;
            int v=channel(o[y*480+x],1);
            if(!in && v!=0) outside++;
            if(in && v<249) inside++;
        }
        char what[112];snprintf(what,sizeof(what),"layer: scaler %d: black outside the layer, its colour inside (%d/%d wrong)",mode,outside,inside);
        expect(!outside && !inside,what);
    }
    if(failures) {printf("FAIL scaler host check: %d\n",failures);return 1;}
    printf("PASS scaler host check\n");
    return 0;
}

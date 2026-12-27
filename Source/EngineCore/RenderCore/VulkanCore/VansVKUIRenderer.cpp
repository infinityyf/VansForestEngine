#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKUIRenderer.h"
#include "VansVKBuffer.h"
#include "VansVKImage.h"
#include "VansShader.h"
#include "../VansShaderManager.h"
#include "../../Util/VansLog.h"
#include <cstring>
#include <unordered_map>

namespace VansGraphics
{
    namespace
    {
        using namespace VansRuntime;
        constexpr uint32_t MaxPages=64;
        struct VansUIPage
        {
            VansVKImage image;
            VkDescriptorSet set=VK_NULL_HANDLE;
            uint32_t width=0,height=0,channels=0;
            uint32_t x=0,y=0,row=0;
            bool srgb=false, ready=false;
            std::vector<VkBufferImageCopy> copies;
            bool Place(uint32_t w,uint32_t h,uint32_t& left,uint32_t& top)
            {
                if (w>width || h>height) return false;
                if (x+w>width)
                {
                    if (y+row+h>height) return false;
                    y+=row;
                    row=x=0;
                }
                if (y+h>height) return false;
                left=x; top=y;
                x+=w; row=std::max(row,h);
                return true;
            }

            void Barrier(VkCommandBuffer cmd,bool upload)
            {
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.image=image.GetImage();
                barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                barrier.oldLayout=upload ? (ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED)
                                         : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout=upload ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.srcAccessMask=upload ? (ready ? VK_ACCESS_SHADER_READ_BIT : 0) : VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask=upload ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(cmd,upload ? (ready ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT)
                                                : VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     upload ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     0,0,nullptr,0,nullptr,1,&barrier);
            }
        };

        struct VansUITile
        {
            std::weak_ptr<const VansUITexture> source;
            VansUIPage* page=nullptr;
            uint32_t x=0,y=0;
        };

        struct VansUIBatch { VkDescriptorSet set; uint32_t first,count; };
        struct VansUISlot
        {
            VkDevice device=VK_NULL_HANDLE;
            VkDescriptorPool pool=VK_NULL_HANDLE;
            VansVKBuffer vertex,staging;
            std::vector<std::unique_ptr<VansUIPage>> pages;
            std::unordered_map<const VansUITexture*,VansUITile> tiles;
            std::vector<std::uint8_t> uploads;
            std::vector<VansUIVertex> vertices;
            std::vector<VansUIBatch> batches;
            VansUIFrameList last;
            size_t writtenBytes=0;
            bool pending=false;

            ~VansUISlot()
            {
                if (pool) vkDestroyDescriptorPool(device,pool,nullptr);
                for (auto& page:pages) page->image.DestroyVulkanImage(device);
                if (vertex.GetNativeBuffer()) vertex.DestroyVulkanBuffer(device);
                if (staging.GetNativeBuffer()) staging.DestroyVulkanBuffer(device);
            }

            bool Init(VkDevice d)
            {
                device=d;
                VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,MaxPages};
                VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                info.maxSets=MaxPages;
                info.poolSizeCount=1;
                info.pPoolSizes=&size;
                return vkCreateDescriptorPool(device,&info,nullptr,&pool)==VK_SUCCESS;
            }

            VansUIPage* NewPage(uint32_t w,uint32_t h,uint32_t channels,bool srgb,VkDescriptorSetLayout layout,VkSampler sampler)
            {
                if (pages.size()>=MaxPages) return nullptr;
                auto owner=std::make_unique<VansUIPage>();
                auto& page=*owner;
                page.channels=channels;
                page.srgb=srgb;
                bool jumbo=w>1024 || h>1024;
                page.width=jumbo ? w : 1024;
                page.height=jumbo ? h : 1024;
                auto format=channels==1 ? VK_FORMAT_R8_UNORM : srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
                if (!page.image.CreateVulkanImage(device,{page.width,page.height,1},format,1,1,VK_IMAGE_TYPE_2D,
                    VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_SAMPLE_COUNT_1_BIT)) return nullptr;
                pages.push_back(std::move(owner));
                VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                alloc.descriptorPool=pool;
                alloc.descriptorSetCount=1;
                alloc.pSetLayouts=&layout;
                if (vkAllocateDescriptorSets(device,&alloc,&page.set)!=VK_SUCCESS) return nullptr;
                VkDescriptorImageInfo image{sampler,page.image.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet=page.set;
                write.descriptorCount=1;
                write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo=&image;
                vkUpdateDescriptorSets(device,1,&write,0,nullptr);
                return &page;
            }

            bool Acquire(const VansUITexturePtr& source,VkDescriptorSetLayout layout,VkSampler sampler,VansUITile& tile)
            {
                auto& cached=tiles[source.get()];
                if (cached.page && (!source || !cached.source.expired())) { tile=cached; return true; }
                const uint32_t w=source ? source->width : 1,h=source ? source->height : 1,c=source ? source->channels : 1;
                if (source && !source->Valid()) return false;
                const bool srgb=source && source->srgb;
                for (auto& page:pages)
                    if (page->channels==c && page->srgb==srgb && page->Place(w+2,h+2,tile.x,tile.y)) { tile.page=page.get(); break; }
                if (!tile.page)
                {
                    tile.page=NewPage(w+2,h+2,c,srgb,layout,sampler);
                    if (!tile.page || !tile.page->Place(w+2,h+2,tile.x,tile.y)) return false;
                }
                VkBufferImageCopy copy{};
                copy.bufferOffset=(uploads.size()+3)&~size_t(3);
                copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                copy.imageOffset={int(tile.x),int(tile.y),0};
                copy.imageExtent={w+2,h+2,1};
                tile.page->copies.push_back(copy);
                auto pitch=size_t(w+2)*c;
                uploads.resize(copy.bufferOffset+pitch*(h+2));
                auto dst=uploads.data()+copy.bufferOffset;
                // 边缘重复一个像素，避免线性采样混入相邻图标。
                if (!source) std::memset(dst,255,9);
                else
                {
                    for (uint32_t y=0;y<h;++y)
                    {
                        auto* row=dst+pitch*(y+1);
                        const auto* src=source->pixels.data()+size_t(y)*w*c;
                        std::memcpy(row,src,c);
                        std::memcpy(row+c,src,size_t(w)*c);
                        std::memcpy(row+c*(w+1),src+c*(w-1),c);
                    }
                    std::memcpy(dst,dst+pitch,pitch);
                    std::memcpy(dst+pitch*(h+1),dst+pitch*h,pitch);
                }
                ++tile.x; ++tile.y;
                tile.source=source;
                cached=tile;
                return true;
            }

            bool FillBuffer(VansVKBuffer& buffer,VkBufferUsageFlags usage,const void* data,size_t size)
            {
                if (!size) return true;
                if (buffer.GetBufferSize()<size || !buffer.GetNativeBuffer())
                {
                    if (buffer.GetNativeBuffer()) buffer.DestroyVulkanBuffer(device);
                    if (!buffer.CreatVulkanBuffer(device,(size+4095)&~size_t(4095),VK_FORMAT_UNDEFINED,usage,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
                        !buffer.PersistentMap()) return false;
                }
                buffer.UpdateMapped(data,0,size);
                buffer.FlushMappedRange(0,size);
                return true;
            }

            bool Record(VkCommandBuffer cmd,VkDescriptorSetLayout layout,VkSampler sampler,const VansUIFrameList& frames)
            {
                writtenBytes=0;
                if (last==frames) return true;
                batches.clear();
                vertices.clear();
                uploads.clear();
                for (auto& frame:frames)
                {
                    if (!frame || !frame->width || !frame->height) return false;
                    for (auto& range:frame->ranges)
                    {
                        VansUITile tile;
                        if (size_t(range.first)+range.count>frame->vertices.size() ||
                            !Acquire(range.texture,layout,sampler,tile)) return false;
                        auto& page=*tile.page;
                        if (batches.empty() || batches.back().set!=page.set)
                            batches.push_back({page.set,uint32_t(vertices.size()),0});
                        batches.back().count+=range.count;
                        const float w=range.texture ? float(range.texture->width) : 1.f;
                        const float h=range.texture ? float(range.texture->height) : 1.f;
                        for (uint32_t i=0;i<range.count;++i)
                        {
                            auto v=frame->vertices[range.first+i];
                            v.u=(tile.x+v.u*w)/page.width*(page.channels==1 ? -1.f : 1.f);
                            v.v=(tile.y+v.v*h)/page.height;
                            vertices.push_back(v);
                        }
                    }
                }
                if (!FillBuffer(vertex,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,vertices.data(),vertices.size()*sizeof(VansUIVertex)) ||
                    !FillBuffer(staging,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,uploads.data(),uploads.size())) return false;
                for (auto& p:pages)
                {
                    if (p->copies.empty()) continue;
                    p->Barrier(cmd,true);
                    vkCmdCopyBufferToImage(cmd,staging.GetNativeBuffer(),p->image.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        uint32_t(p->copies.size()),p->copies.data());
                    p->Barrier(cmd,false);
                    p->ready=true;
                    p->copies.clear();
                }
                writtenBytes=vertices.size()*sizeof(VansUIVertex)+uploads.size();
                if (uploads.capacity()>4*1024*1024) std::vector<std::uint8_t>().swap(uploads);
                last=frames;
                return true;
            }
        };
    }

    struct VansVKUIRenderer::Impl
    {
        VkDevice device=VK_NULL_HANDLE;
        VkDescriptorSetLayout setLayout=VK_NULL_HANDLE;
        VkSampler sampler=VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout=VK_NULL_HANDLE;
        VkPipeline pipeline=VK_NULL_HANDLE;
        std::vector<std::unique_ptr<VansUISlot>> slots;
        VansUISlot* active=nullptr;

        ~Impl()
        {
            slots.clear();
            if (pipeline) vkDestroyPipeline(device,pipeline,nullptr);
            if (pipelineLayout) vkDestroyPipelineLayout(device,pipelineLayout,nullptr);
            if (sampler) vkDestroySampler(device,sampler,nullptr);
            if (setLayout) vkDestroyDescriptorSetLayout(device,setLayout,nullptr);
        }

        bool Init(VkDevice d,VkRenderPass pass)
        {
            device=d;
            auto shader=VansShaderManager::Get().FindGraphicsShader("ForestUI");
            if (!shader) return false;
            VkPipelineShaderStageCreateInfo stages[2]{};
            for (uint32_t i=0;i<2;++i)
            {
                auto stage=i==0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
                auto it=shader->m_ShaderModuleDataMap.find(stage);
                if (it==shader->m_ShaderModuleDataMap.end() || !it->second.m_ShaderModule) return false;
                stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stages[i].stage=stage;
                stages[i].module=it->second.m_ShaderModule;
                stages[i].pName="main";
            }
            VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount=1;
            info.pBindings=&binding;
            if (vkCreateDescriptorSetLayout(d,&info,nullptr,&setLayout)!=VK_SUCCESS) return false;
            VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            sampling.minFilter=sampling.magFilter=VK_FILTER_LINEAR;
            sampling.addressModeU=sampling.addressModeV=sampling.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (vkCreateSampler(d,&sampling,nullptr,&sampler)!=VK_SUCCESS) return false;
            VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT,0,8};
            VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layout.setLayoutCount=1;
            layout.pSetLayouts=&setLayout;
            layout.pushConstantRangeCount=1;
            layout.pPushConstantRanges=&push;
            if (vkCreatePipelineLayout(d,&layout,nullptr,&pipelineLayout)!=VK_SUCCESS) return false;

            VkVertexInputBindingDescription stream{0,sizeof(VansUIVertex),VK_VERTEX_INPUT_RATE_VERTEX};
            VkVertexInputAttributeDescription attrs[]={
                {0,0,VK_FORMAT_R32G32_SFLOAT,offsetof(VansUIVertex,x)},
                {1,0,VK_FORMAT_R32G32_SFLOAT,offsetof(VansUIVertex,u)},
                {2,0,VK_FORMAT_R8G8B8A8_UNORM,offsetof(VansUIVertex,rgba)}};
            VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            vertex.vertexBindingDescriptionCount=1;
            vertex.pVertexBindingDescriptions=&stream;
            vertex.vertexAttributeDescriptionCount=3;
            vertex.pVertexAttributeDescriptions=attrs;
            VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount=viewport.scissorCount=1;
            VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            raster.polygonMode=VK_POLYGON_MODE_FILL;
            raster.cullMode=VK_CULL_MODE_NONE;
            raster.lineWidth=1;
            VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            VkPipelineColorBlendAttachmentState blend{};
            blend.blendEnable=VK_TRUE;
            blend.colorWriteMask=0xf;
            blend.srcColorBlendFactor=blend.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
            blend.dstColorBlendFactor=blend.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.colorBlendOp=blend.alphaBlendOp=VK_BLEND_OP_ADD;
            VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            color.attachmentCount=1;
            color.pAttachments=&blend;
            VkDynamicState states[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount=2;
            dynamic.pDynamicStates=states;
            VkGraphicsPipelineCreateInfo desc{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            desc.stageCount=2;
            desc.pStages=stages;
            desc.pVertexInputState=&vertex;
            desc.pInputAssemblyState=&assembly;
            desc.pViewportState=&viewport;
            desc.pRasterizationState=&raster;
            desc.pMultisampleState=&samples;
            desc.pDepthStencilState=&depth;
            desc.pColorBlendState=&color;
            desc.pDynamicState=&dynamic;
            desc.layout=pipelineLayout;
            desc.renderPass=pass;
            return vkCreateGraphicsPipelines(d,VK_NULL_HANDLE,1,&desc,nullptr,&pipeline)==VK_SUCCESS;
        }
    };

    VansVKUIRenderer::VansVKUIRenderer()=default;
    VansVKUIRenderer::~VansVKUIRenderer()=default;
    void VansVKUIRenderer::ShutdownAtIdle() { m_Impl.reset(); }

    bool VansVKUIRenderer::Prepare(VkDevice device,VkCommandBuffer cmd,VkRenderPass pass,
        uint32_t slot,const VansUIFrameList& frames)
    {
        if (m_Impl) m_Impl->active=nullptr;
        if (frames.empty())
        {
            if (m_Impl && slot<m_Impl->slots.size()) m_Impl->slots[slot].reset();
            return true;
        }
        if (!m_Impl)
        {
            auto candidate=std::make_unique<Impl>();
            if (!candidate->Init(device,pass)) { VANS_LOG_ERROR("[ForestUI] Vulkan pipeline creation failed"); return false; }
            m_Impl=std::move(candidate);
        }
        if (m_Impl->slots.size()<=slot) m_Impl->slots.resize(slot+1);
        auto& target=m_Impl->slots[slot];
        if (target && target->pending) target.reset();
        if (target && target->last!=frames && target->pages.size()>4)
        {
            size_t expired=0;
            for (auto& entry:target->tiles) if (entry.first && entry.second.source.expired()) ++expired;
            if (expired>target->tiles.size()/2 || (expired && target->pages.size()>16)) target.reset();
        }
        if (!target)
        {
            target=std::make_unique<VansUISlot>();
            if (!target->Init(device)) { target.reset(); return false; }
        }
        target->pending=true;
        if (!target->Record(cmd,m_Impl->setLayout,m_Impl->sampler,frames)) return false;
        m_Impl->active=target.get();
        return true;
    }

    VansVKUIStats VansVKUIRenderer::Stats() const
    {
        VansVKUIStats stats;
        if (!m_Impl) return stats;
        if (auto* active=m_Impl->active)
        {
            stats.writtenBytes=active->writtenBytes;
            stats.draws=uint32_t(active->batches.size());
        }
        for (auto& slot:m_Impl->slots)
        {
            if (!slot) continue;
            stats.bufferBytes+=slot->vertex.GetBufferSize()+slot->staging.GetBufferSize();
            for (auto& page:slot->pages)
            {
                ++stats.pages;
                stats.atlasBytes+=uint64_t(page->width)*page->height*page->channels;
            }
        }
        return stats;
    }

    void VansVKUIRenderer::Draw(VkCommandBuffer cmd)
    {
        if (!m_Impl || !m_Impl->active || m_Impl->active->batches.empty()) return;
        auto& slot=*m_Impl->active;
        auto& frame=*slot.last.front();
        float pixelToClip[]={2.f/frame.width,2.f/frame.height};
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_Impl->pipeline);
        vkCmdPushConstants(cmd,m_Impl->pipelineLayout,VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(pixelToClip),pixelToClip);
        VkBuffer buffer=slot.vertex.GetNativeBuffer();
        VkDeviceSize offset=0;
        vkCmdBindVertexBuffers(cmd,0,1,&buffer,&offset);
        for (auto& batch:slot.batches)
        {
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_Impl->pipelineLayout,0,1,&batch.set,0,nullptr);
            vkCmdDraw(cmd,batch.count,1,batch.first,0);
        }
    }

    void VansVKUIRenderer::Submitted(bool success)
    {
        if (!m_Impl || !m_Impl->active) return;
        m_Impl->active->pending=!success;
        m_Impl->active=nullptr;
    }
}

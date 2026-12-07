
#include <tlVk/StagingArena.h>
#include <tlVk/Vk.h>

#include <FL/vk_enum_string_helper.h>

namespace tl
{
    
    namespace vlk
    {
        StagingArena::StagingArena(Fl_Vk_Context& ictx, VkDeviceSize size) :
            ctx(ictx)
        {
            _size = size;
            
            VkBufferCreateInfo bufInfo = {};
            bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufInfo.size = size;
            bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

            VmaAllocationCreateInfo allocInfo = {};
            allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                              VMA_ALLOCATION_CREATE_MAPPED_BIT; // Map automatically

            VK_CHECK(vmaCreateBuffer(ctx.allocator, &bufInfo, &allocInfo,
                                     &_buffer, &_alloc, nullptr));
        
            VK_CHECK(vmaMapMemory(ctx.allocator, _alloc, &_mapped));
        }
    
        StagingArena::~StagingArena()
        {
            vmaUnmapMemory(ctx.allocator, _alloc);
            vmaDestroyBuffer(ctx.allocator, _buffer, _alloc);
        }
    
    }  // vlk

}  // tl

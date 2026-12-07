#pragma oncex

namespace tl
{
    
    namespace vlk
    {

        class StagingArena
        {
        public:
            StagingArena(Fl_Vk_Context& ctx, VkDeviceSize size);
            ~StagingArena();

            void reset() { _offset = 0; }

            // Returns false if the arena is full.
            bool alloc(VkDeviceSize size, uint8_t*& ptr, VkDeviceSize& offset)
                {
                    const VkDeviceSize align = 256;
                    VkDeviceSize o = (_offset + align - 1) & ~(align - 1);
                    if (o + size > _size) return false;
                    ptr = _mapped + o;
                    offset = o;
                    _offset = o + size;
                    return true;
                }

            VkBuffer buffer() const { return _buffer; }
        
        private:
            Fl_Vk_Context& ctx;
            VkBuffer _buffer;
            VmaAllocation _alloc;
            uint8_t* _mapped;
            VkDeviceSize _size, _offset = 0;
        };

    }

}

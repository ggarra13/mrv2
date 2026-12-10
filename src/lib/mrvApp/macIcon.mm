#import <Cocoa/Cocoa.h>

extern "C" void mrv2_set_dock_icon(const char* path)
{
    @autoreleasepool
    {
        NSString* p = [NSString stringWithUTF8String:path];
        NSImage* image = [[NSImage alloc] initWithContentsOfFile:p];
        if (image)
            [NSApp setApplicationIconImage:image];
    }
}

#ifndef HOST_STUB_LINUX_FB_H
#define HOST_STUB_LINUX_FB_H
struct fb_var_screeninfo { unsigned int xres, yres, xres_virtual, yres_virtual, bits_per_pixel; };
#define FBIOGET_VSCREENINFO 0
#define FBIOPAN_DISPLAY 0
#endif

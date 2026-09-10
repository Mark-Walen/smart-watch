#include <rtthread.h>
#include <rtdevice.h>
#include "drv_lcd.h"

#define TEST_MAX_WIDTH      410U
#define TEST_MAX_HEIGHT     502U

static void fill_rgb565(uint16_t *buffer, uint32_t pixels, uint16_t color)
{
    uint32_t i;

    for (i = 0; i < pixels; ++i)
    {
        buffer[i] = color;
    }
}

static void show_solid(rt_device_t lcd, uint16_t *framebuffer,
                       uint16_t width, uint16_t height, uint16_t color)
{
    fill_rgb565(framebuffer, (uint32_t)width * height, color);
    rt_graphix_ops(lcd)->set_window(0, 0, width - 1, height - 1);
    rt_graphix_ops(lcd)->draw_rect((const char *)framebuffer,
                                  0, 0, width - 1, height - 1);
}

int main(void)
{
    static const uint16_t colors[] = {
        0xF800, /* red */
        0x07E0, /* green */
        0x001F, /* blue */
        0xFFFF, /* white */
        0x0000  /* black */
    };
    struct rt_device_graphic_info info;
    rt_device_t lcd;
    uint16_t *framebuffer;
    uint16_t format = RTGRAPHIC_PIXEL_FORMAT_RGB565;
    unsigned int color_index = 0;

    rt_kprintf("\nSF32LB52J native SiFli CO5300 driver test\n");
    rt_kprintf("Using SiFli CO5300 driver with OSPTEK write-only probe adapter\n");

    lcd = rt_device_find("lcd");
    if (lcd == RT_NULL)
    {
        rt_kprintf("FATAL: RT-Thread lcd device not registered\n");
        return -RT_ERROR;
    }

    if (rt_device_open(lcd, RT_DEVICE_OFLAG_RDWR) != RT_EOK)
    {
        rt_kprintf("FATAL: native CO5300 probe/open failed; check ReadID log\n");
        return -RT_ERROR;
    }

    if (rt_device_control(lcd, RTGRAPHIC_CTRL_GET_INFO, &info) != RT_EOK)
    {
        rt_kprintf("FATAL: cannot read LCD geometry\n");
        return -RT_ERROR;
    }

    rt_kprintf("Native LCD ready: %ux%u, %u bpp, align=%u\n",
               info.width, info.height, info.bits_per_pixel, info.draw_align);

    if ((info.width == 0) || (info.width > TEST_MAX_WIDTH) ||
        (info.height == 0) || (info.height > TEST_MAX_HEIGHT))
    {
        rt_kprintf("FATAL: unsupported native geometry %ux%u\n",
                   info.width, info.height);
        return -RT_ERROR;
    }

    framebuffer = rt_malloc((rt_size_t)info.width * info.height * sizeof(*framebuffer));
    if (framebuffer == RT_NULL)
    {
        rt_kprintf("FATAL: cannot allocate %u-byte full-frame buffer\n",
                   info.width * info.height * sizeof(*framebuffer));
        return -RT_ENOMEM;
    }
    rt_kprintf("Full-frame buffer ready at %p (%u bytes)\n", framebuffer,
               info.width * info.height * sizeof(*framebuffer));

    rt_device_control(lcd, RTGRAPHIC_CTRL_SET_BUF_FORMAT, &format);

    while (1)
    {
        rt_kprintf("Native CO5300 solid test color=%u\n", color_index);
        show_solid(lcd, framebuffer, info.width, info.height, colors[color_index]);
        color_index = (color_index + 1) % (sizeof(colors) / sizeof(colors[0]));
        rt_thread_mdelay(2000);
    }
}

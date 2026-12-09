#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include "GUI.h"

void TouchTask(void)
{
    printf("!!! Native Touch Task Started !!!\n");
    
    // 直接打开标准的 Linux 触摸设备，不再使用 tslib
    int fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("Error: Cannot open /dev/input/event0\n");
        return;
    }

    struct input_event ev;
    int x = 0, y = 0, pressed = 0;

    while (1) {
        if (read(fd, &ev, sizeof(ev)) > 0) {
            
            // 探针：你按屏幕，终端就会打印这行
            printf("EV: type=%d, code=%d, value=%d\n", ev.type, ev.code, ev.value);

            if (ev.type == EV_ABS) {
                if (ev.code == ABS_X) x = ev.value;
                if (ev.code == ABS_Y) y = ev.value;
                if (ev.code == ABS_PRESSURE) pressed = (ev.value > 0);
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                pressed = ev.value;
            } else if (ev.type == EV_SYN) {
                if (pressed) {
                    // 【终极修改】：将 0~4095 的 ADC 原始坐标，等比例映射到屏幕的 240x320
                    int screen_x = x * 240 / 4095;
                    int screen_y = y * 320 / 4095;
                    
                    // 如果发现触摸上下或左右是反的，取消下面两行代码的注释：
                    // screen_x = 240 - screen_x; 
                    // screen_y = 320 - screen_y;

                    GUI_TOUCH_StoreState(screen_x, screen_y);
                } else {
                    GUI_TOUCH_StoreState(-1, -1);
                }
            }
        }
        usleep(10000); 
    }
}

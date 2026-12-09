#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include "GUI.h"

void TouchTask(void)
{
    printf("!!! Native Touch Task Started !!!\n");
    
    // 打开标准的触摸设备
    int fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("Error: Cannot open /dev/input/event0\n");
        return;
    }

    struct input_event ev;
    int x = 0, y = 0, pressed = 0;
    int last_x = 0, last_y = 0, last_pressed = 0;

    while (1) {
        if (read(fd, &ev, sizeof(ev)) > 0) {
            
            // 探针：你一按屏幕，终端就会打印下面这行
            printf("EV: type=%d, code=%d, value=%d\n", ev.type, ev.code, ev.value);

            if (ev.type == EV_ABS) {
                if (ev.code == ABS_X) x = ev.value;
                if (ev.code == ABS_Y) y = ev.value;
                if (ev.code == ABS_PRESSURE) pressed = (ev.value > 0);
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                pressed = ev.value;
            } else if (ev.type == EV_SYN) {
                if (pressed) {
                    // 如果你发现按左下角，程序认成了右上角，就把这里的 x 和 y 改成 240-x 或 320-y
                    GUI_TOUCH_StoreState(x, y);
                } else {
                    GUI_TOUCH_StoreState(-1, -1);
                }
            }
        }
        usleep(10000); // 10ms
    }
}

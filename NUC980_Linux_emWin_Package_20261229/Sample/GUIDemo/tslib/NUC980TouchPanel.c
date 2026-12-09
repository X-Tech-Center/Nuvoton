/***************************************************************************
 *  文件名 : NUC980TouchPanel.c
 *  说明   : NUC980 (Linux evdev) 触摸屏 -> emWin 指针输入
 *
 *  由 main.c 中的 TouchTask_ISR 线程调用:
 *      pthread_create(&tid2, NULL, TouchTask_ISR, (void *)"TouchTask");
 *
 *  -----------------------------------------------------------------------
 *  为什么原来的代码光标会跑到右下方?
 *
 *      旧代码把 ADC 原始值写死成:
 *          screen_x = x * 240 / 2048;
 *          screen_y = y * 320 / 3200;
 *
 *      NUC980 片内触摸 ADC 是 12 位，/dev/input/eventX 上报的 ABS_X / ABS_Y
 *      一般是 0 ~ 4095。用 2048 / 3200 当分母，相当于把坐标放大了 2 倍 /
 *      1.28 倍: 手指在左边 44% 的位置，emWin 收到的是 87% 的位置，
 *      所以光标总被"甩"到右下方。
 *
 *      现在不再写死分母: 打开设备后用 EVIOCGABS 向驱动查询真实的
 *      absmin / absmax，再按比例映射到 g_xres x g_yres。
 *      如果驱动没有上报范围，则使用下面的 TOUCH_RAW_* 缺省值。
 *
 *  -----------------------------------------------------------------------
 *  如果换了屏 / 排线方向不对，只改下面三个宏即可:
 *      TOUCH_SWAP_XY   X/Y 对调
 *      TOUCH_INVERT_X  左右镜像
 *      TOUCH_INVERT_Y  上下镜像
 *
 *  TOUCH_DEBUG = 1 时，串口会打印原始坐标，例如:
 *      [TOUCH] raw=(2048, 1600) -> screen=(119, 125)
 *  手指点屏幕四个角，看 raw 值是否落在范围两端，就能判断方向宏要不要改。
 *
 *  -----------------------------------------------------------------------
 *  "中间准、越靠边越偏，光标总是往中间缩" 怎么修?
 *
 *      说明这块屏实际能到的 raw 范围比 0~4095 窄(常见 300~3800)。
 *      标定步骤:
 *        1) 保持 TOUCH_DEBUG = 1，跑起来;
 *        2) 依次点显示区四个角(尽量点到最边上)，每点完一个松开;
 *        3) 串口会打印:
 *             [TOUCH] seen raw: X 356..3702  Y 402..3690
 *        4) 把 TOUCH_RAW_FORCE 改成 1，并把下面四个宏改成这组值;
 *        5) 重新编译。想再贴边一点，可以把 MIN 再减 20、MAX 再加 20。
 ***************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#include "GUI.h"

/* ======================================================================= */
/*  可配置项                                                               */
/* ======================================================================= */

/* 触摸设备节点。若不是 event0，可用 cat /proc/bus/input/devices 确认      */
#define TOUCH_DEVICE        "/dev/input/event0"

/* 方向配置                                                               */
#define TOUCH_SWAP_XY       0    /* 1 = X / Y 轴对调                     */
#define TOUCH_INVERT_X      0    /* 1 = 左右镜像                         */
#define TOUCH_INVERT_Y      0    /* 1 = 上下镜像                         */

/* 驱动没有上报范围时使用的缺省值 (NUC980 片内 12bit ADC)                 */
#define TOUCH_RAW_X_MIN     0
#define TOUCH_RAW_X_MAX     4095
#define TOUCH_RAW_Y_MIN     0
#define TOUCH_RAW_Y_MAX     4095

/* 置 1 时忽略驱动上报的范围，强制使用上面四个值。
 * 标定完把这里改成 1，四个宏换成实测值，边缘就准了。                      */
#define TOUCH_RAW_FORCE     0

/* 1 = 串口打印原始坐标，调试 / 标定用; 量产可以改成 0                     */
#define TOUCH_DEBUG         1

/* 屏幕分辨率: 在 main.c 里打开 /dev/fb0 后读出                              */
extern int g_xres;
extern int g_yres;

/* ======================================================================= */
/*  内部函数                                                               */
/* ======================================================================= */

typedef struct {
    int Min;
    int Max;
} TOUCH_RANGE;

/*********************************************************************
*
*       _GetRange
*
*  向驱动查询某个坐标轴的真实范围。Code 不存在时再试 CodeAlt
*  (有的驱动只上报 ABS_MT_POSITION_X/Y)。
*  返回 1 表示从驱动拿到了有效范围，0 表示使用了缺省值。
*/
static int _GetRange(int fd, unsigned int Code, unsigned int CodeAlt,
                     TOUCH_RANGE * pRange, int DefMin, int DefMax)
{
    struct input_absinfo Info;
    unsigned int       aCode[2];
    int                i;

    aCode[0] = Code;
    aCode[1] = CodeAlt;
    for (i = 0; i < 2; i++) {
        if (aCode[i] == 0) {
            continue;
        }
        memset(&Info, 0, sizeof(Info));
        if ((ioctl(fd, EVIOCGABS(aCode[i]), &Info) == 0) &&
            (Info.maximum > Info.minimum)) {
            pRange->Min = Info.minimum;
            pRange->Max = Info.maximum;
            return 1;
        }
    }
    pRange->Min = DefMin;
    pRange->Max = DefMax;
    return 0;
}

/*********************************************************************
*
*       _Map
*
*  原始值 -> 屏幕像素:  (raw - min) * (size - 1) / (max - min)
*/
static int _Map(int Raw, const TOUCH_RANGE * pRange, int Size)
{
    if ((pRange->Max <= pRange->Min) || (Size <= 1)) {
        return 0;
    }
    if (Raw < pRange->Min) {
        Raw = pRange->Min;
    }
    if (Raw > pRange->Max) {
        Raw = pRange->Max;
    }
    return (Raw - pRange->Min) * (Size - 1) / (pRange->Max - pRange->Min);
}

static int _Clamp(int v, int Max)
{
    if (v < 0) {
        return 0;
    }
    if (v > Max) {
        return Max;
    }
    return v;
}

/* ======================================================================= */
/*  触摸任务                                                               */
/* ======================================================================= */

void TouchTask(void)
{
    int    fd;
    int    HasBtnTouch = 0;
    int    RawX = 0;
    int    RawY = 0;
    int    Pressed = 0;
    int    LastX = -1;
    int    LastY = -1;
    int    LastPressed = 0;
    int    SeenXMin = INT_MAX;
    int    SeenXMax = INT_MIN;
    int    SeenYMin = INT_MAX;
    int    SeenYMax = INT_MIN;
    int    PressSamples = 0;      /* 本次按下已收到的采样数 */
    int    XSize;
    int    YSize;
    char   Name[64];
    struct input_event ev;
    unsigned long      KeyBits[16];   /* 32bit ARM: 16*32 = 512 bit，够到 BTN_TOUCH(330) */
    TOUCH_RANGE RangeX;
    TOUCH_RANGE RangeY;

    XSize = (g_xres > 0) ? g_xres : 240;
    YSize = (g_yres > 0) ? g_yres : 320;

    /*
     * 稍等一下，让 MainTask 先把 GUI_Init() 跑完，避免开机的头 100ms
     * 内正好碰到屏幕时往还没初始化的 PID 模块里塞数据。
     */
    usleep(100000);

    fd = open(TOUCH_DEVICE, O_RDONLY);
    if (fd < 0) {
        printf("[TOUCH] open %s failed, errno = %d\n", TOUCH_DEVICE, errno);
        return;
    }

    Name[0] = '\0';
    if (ioctl(fd, EVIOCGNAME(sizeof(Name) - 1), Name) >= 0) {
        printf("[TOUCH] device %s : %s\n", TOUCH_DEVICE, Name);
    }

    /*
     * 判断驱动是否上报 BTN_TOUCH。有 BTN_TOUCH 就以它为准，
     * 没有的话才用 ABS_PRESSURE 判断按下 / 抬起。
     */
    memset(KeyBits, 0, sizeof(KeyBits));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(KeyBits)), KeyBits) >= 0) {
        if (KeyBits[BTN_TOUCH / (8 * sizeof(unsigned long))] &
            (1UL << (BTN_TOUCH % (8 * sizeof(unsigned long))))) {
            HasBtnTouch = 1;
        }
    }

    if (!_GetRange(fd, ABS_X, ABS_MT_POSITION_X, &RangeX, TOUCH_RAW_X_MIN, TOUCH_RAW_X_MAX)) {
        printf("[TOUCH] ABS_X range not reported by driver, use default\n");
    }
    if (!_GetRange(fd, ABS_Y, ABS_MT_POSITION_Y, &RangeY, TOUCH_RAW_Y_MIN, TOUCH_RAW_Y_MAX)) {
        printf("[TOUCH] ABS_Y range not reported by driver, use default\n");
    }
#if TOUCH_RAW_FORCE
    RangeX.Min = TOUCH_RAW_X_MIN;
    RangeX.Max = TOUCH_RAW_X_MAX;
    RangeY.Min = TOUCH_RAW_Y_MIN;
    RangeY.Max = TOUCH_RAW_Y_MAX;
    printf("[TOUCH] raw range forced by macro\n");
#endif
    printf("[TOUCH] raw X %d..%d, raw Y %d..%d, screen %dx%d, BTN_TOUCH %d\n",
           RangeX.Min, RangeX.Max, RangeY.Min, RangeY.Max, XSize, YSize, HasBtnTouch);

    while (1) {
        ssize_t n;

        n = read(fd, &ev, sizeof(ev));            /* 阻塞读，不占 CPU */
        if (n != (ssize_t)sizeof(ev)) {
            if ((n < 0) && (errno == EINTR)) {
                continue;
            }
            usleep(10000);
            continue;
        }

        switch (ev.type) {
        case EV_ABS:
            switch (ev.code) {
            case ABS_X:
            case ABS_MT_POSITION_X:
                RawX = ev.value;
                break;
            case ABS_Y:
            case ABS_MT_POSITION_Y:
                RawY = ev.value;
                break;
            case ABS_PRESSURE:
                if (!HasBtnTouch) {
                    Pressed = (ev.value > 0);
                }
                break;
            case ABS_MT_TRACKING_ID:
                Pressed = (ev.value >= 0);
                break;
            default:
                break;
            }
            break;

        case EV_KEY:
            if (ev.code == BTN_TOUCH) {
                Pressed = (ev.value != 0);
            }
            break;

        case EV_SYN:
            if (ev.code == SYN_REPORT) {
                int x;
                int y;

                if (TOUCH_SWAP_XY) {
                    x = _Map(RawY, &RangeY, XSize);
                    y = _Map(RawX, &RangeX, YSize);
                } else {
                    x = _Map(RawX, &RangeX, XSize);
                    y = _Map(RawY, &RangeY, YSize);
                }
                if (TOUCH_INVERT_X) {
                    x = (XSize - 1) - x;
                }
                if (TOUCH_INVERT_Y) {
                    y = (YSize - 1) - y;
                }
                x = _Clamp(x, XSize - 1);
                y = _Clamp(y, YSize - 1);

                if (Pressed) {
                    /*
                     * 记录本次运行中实际见过的最小 / 最大 raw 值。
                     * 依次点屏幕四个角，再松手，串口就会打印出真实量程。
                     * 前两个采样丢掉，避免按下瞬间的抖动值把范围带偏。
                     */
                    PressSamples++;
                    if (PressSamples > 2) {
                        if (RawX < SeenXMin) SeenXMin = RawX;
                        if (RawX > SeenXMax) SeenXMax = RawX;
                        if (RawY < SeenYMin) SeenYMin = RawY;
                        if (RawY > SeenYMax) SeenYMax = RawY;
                    }
                    if ((!LastPressed) || (x != LastX) || (y != LastY)) {
                        GUI_TOUCH_StoreState(x, y);
#if TOUCH_DEBUG
                        if ((!LastPressed) || (abs(x - LastX) >= 8) || (abs(y - LastY) >= 8)) {
                            printf("[TOUCH] raw=(%4d,%4d) -> screen=(%3d,%3d)\n",
                                   RawX, RawY, x, y);
                        }
#endif
                    }
                    LastX     = x;
                    LastY     = y;
                    LastPressed = 1;
                } else if (LastPressed) {
                    GUI_TOUCH_StoreState(-1, -1);      /* 任意坐标为负 = 抬起 */
#if TOUCH_DEBUG
                    printf("[TOUCH] released\n");
                    if (SeenXMin <= SeenXMax) {
                        printf("[TOUCH] seen raw: X %d..%d  Y %d..%d  (screen %dx%d)\n",
                               SeenXMin, SeenXMax, SeenYMin, SeenYMax, XSize, YSize);
                    }
#endif
                    LastX     = -1;
                    LastY     = -1;
                    LastPressed = 0;
                    PressSamples = 0;
                }
            }
            break;

        default:
            break;
        }
    }
}

/*************************** End of file ****************************/

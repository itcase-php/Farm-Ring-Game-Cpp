#pragma once
#include <algorithm>

namespace farm {
    constexpr int CanvasWidth = 900;
    constexpr int CanvasHeight = 1600;
    struct CanvasPoint { float x, y; bool inside; };
    struct WindowArea { int x,y,width,height,left=0,top=0,right=0,bottom=0; };
    struct WindowPlacement {
        int x,y,width,height,minimumWidth,minimumHeight;
        static WindowPlacement Fit(const WindowArea& area) {
            int availableWidth=std::max(1,area.width-area.left-area.right),availableHeight=std::max(1,area.height-area.top-area.bottom);
            int height=std::min(std::max(640,static_cast<int>(area.height*.88)),availableHeight);
            int width=std::max(1,height*CanvasWidth/CanvasHeight);
            if(width>availableWidth) {width=availableWidth;height=std::max(1,width*CanvasHeight/CanvasWidth);}
            //GLFW位置指客户区左上角；边框/标题栏也须一起居中并留在工作区内。
            return {area.x+(availableWidth-width)/2+area.left,area.y+(availableHeight-height)/2+area.top,width,height,std::min(360,width),std::min(640,height)};
        }
    };

    //窗口始终等比例显示900×1600竖屏画布，剩余区域留边，不能拉伸素材
    struct CanvasViewport {
        float scale, x, y, width, height;
        static CanvasViewport Fit(int width, int height) {
            float scale = std::min(static_cast<float>(std::max(1, width)) / CanvasWidth,
                                   static_cast<float>(std::max(1, height)) / CanvasHeight);
            return {scale, (width - CanvasWidth * scale) / 2, (height - CanvasHeight * scale) / 2,
                    CanvasWidth * scale, CanvasHeight * scale};
        }
        //点击先逆变换到设计坐标；留边区域不能误选画布内的对象
        CanvasPoint FromScreen(float screenX, float screenY) const {
            float localX = (screenX - x) / scale, localY = (screenY - y) / scale;
            return {localX, localY, localX >= 0 && localY >= 0 && localX < CanvasWidth && localY < CanvasHeight};
        }
    };
}

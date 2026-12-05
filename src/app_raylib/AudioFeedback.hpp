#pragma once

namespace farm {
    //只传递表现事件，视图回归不链接GameAudio，也不初始化声卡。
    enum class AudioCue { Dispatch, Land, Blocked, Prop, Win, Lose };
}

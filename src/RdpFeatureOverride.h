#pragma once

namespace remote {

// 设备功能开关：-1 跟随全局设置，0 强制关闭，1 强制开启。
inline int ClampOverride(int value) { return value < 0 ? -1 : (value > 0 ? 1 : 0); }

inline bool ResolveFeatureOverride(int overrideValue, bool globalValue) {
    return overrideValue < 0 ? globalValue : overrideValue != 0;
}

// 旧版本在保存前就把“跟随全局”解析成了 0/1，三条同时为 0 只能来自那次写入，
// 因此这类记录一律退回跟随全局，否则全局开启剪贴板后旧设备仍然不通。
inline bool LegacyFeatureOverrides(int& audio, int& microphone, int& clipboard) {
    if (audio != 0 || microphone != 0 || clipboard != 0) return false;
    audio = microphone = clipboard = -1;
    return true;
}

} // namespace remote

#pragma once
#include "RdpSession.h"
#include "RdpWindow.h"
#include "ExDUIR_Func.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace remote {

// Owned by the UI thread. The host resolves the session generation on every tick.
class PerformanceTip {
    using Row = std::pair<std::wstring, std::wstring>;
    std::vector<Row> rows_;
    SessionDetails last_{};
    ULONGLONG sampled_ = 0;
    HWND popup_ = nullptr;
    std::wstring title_;
    static constexpr int width = 342, line = 23;

    static std::wstring Number(double value, const wchar_t* unit = L"", int precision = 1) {
        wchar_t text[64]{};
        std::swprintf(text, 64, L"%.*f%ls", precision, value, unit);
        return text;
    }
    static std::wstring Bytes(double value) {
        if (value >= 1073741824) return Number(value / 1073741824, L" GiB", 2);
        if (value >= 1048576) return Number(value / 1048576, L" MiB", 2);
        return Number(value / 1024, L" KiB");
    }
    static std::wstring Avg(double sum, std::uint64_t count) {
        return count ? Number(sum / count, L" ms", 2) : L"—";
    }
    static const wchar_t* Heading(DetailMode type) {
        switch (type) {
        case DetailMode::Latency: return L"网络质量";
        case DetailMode::Traffic: return L"流量与传输";
        case DetailMode::Pipeline: return L"图像与缓存";
        case DetailMode::Decode: return L"解码性能";
        case DetailMode::Encoding: return L"编码与码流";
        case DetailMode::Frames: return L"帧率与绘制";
        default: return L"";
        }
    }
    void BuildRows(RdpWindowSession& window, SessionDetails& d, double seconds) {
        auto rate = [seconds](auto n) { return seconds > 0 ? Number(n / seconds, L"", 1) : L"—"; };
        auto pair = [](auto a, auto b) { return std::to_wstring(a) + L" / " + std::to_wstring(b); };
        auto ms = [](auto us) { return TcpAckRttMs(us) >= 0 ? Number(us / 1000.0,L" ms",2) : L"—"; };
        auto serverMs = [](unsigned v) {
            return v && v != UINT32_MAX ? std::to_wstring(v) + L" ms" : L"—";
        };
        auto row = [&](const wchar_t* key, std::wstring value) { rows_.emplace_back(key, std::move(value)); };
        if (mode == DetailMode::Latency) {
            row(L"TCP RTT / 最低", d.tcp ? ms(d.rtt.currentUs) + L" / " + ms(d.minUs) : L"—");
            row(L"TCP 平均 RTT", d.rtt.count ? Number(d.rtt.MeanMs(), L" ms", 2) +
                L"（本次 " + std::to_wstring(d.rtt.count) + L" 次）" : L"—");
            row(L"相邻 RTT 变化", d.rtt.hasDelta ? Number(d.rtt.deltaUs/1000.0,L" ms",2) : L"—");
            row(L"服务端最低 / 平均", serverMs(d.serverBaseMs) + L" / " + serverMs(d.serverAverageMs));
            row(L"发送重传 / 接收乱序", d.tcp ? Bytes(d.retrans) + L" / " + Bytes(d.reordered) : L"—");
            row(L"快速重传 / 超时", d.tcp ? pair(d.fast,d.timeouts) : L"—");
            row(L"重复 ACK", d.tcp ? std::to_wstring(d.dup) : L"—");
            return;
        }
        if (mode == DetailMode::Traffic) {
            row(L"TCP 下载", d.tcp ? Bytes(d.rates.download) + L"/s" : L"—");
            row(L"TCP 上传", d.tcp ? Bytes(d.rates.upload) + L"/s" : L"—");
            row(L"TCP 累计收 / 发", d.tcp ? Bytes(d.rx) + L" / " + Bytes(d.tx) : L"—");
            row(L"RDP 收 / 发包", d.protocol ? pair(d.packetsIn,d.packetsOut) : L"—");
            row(L"在途 / 拥塞窗口", d.tcp ? Bytes(d.inFlight) + L" / " + Bytes(d.cwnd) : L"—");
            row(L"RDP 带宽估计", d.bandwidthKbps && d.bandwidthKbps != UINT32_MAX ?
                Number(d.bandwidthKbps/1000.0,L" Mbps",2) : L"—");
            row(L"协商安全协议", d.protocolId == 1 ? L"TLS" : d.protocolId == 2 ? L"NLA / CredSSP" :
                d.protocolId == 8 ? L"NLA / CredSSP EX" : d.protocolId == 0 ? L"标准 RDP" : L"—");
            row(L"TCP 保活", !d.tcp ? L"—" : d.keepAliveSeconds < 0 ? L"关闭" :
                !d.keepAliveSeconds ? L"系统默认" : d.keepAliveApplied ?
                std::to_wstring(d.keepAliveSeconds) + L" 秒后，每 5 秒探测" : L"未应用自定义间隔");
            row(L"可靠 UDP 隧道", d.tunnel == 2 ? L"已建立" : d.tunnel == 1 ? L"协商中" :
                d.tunnel == 0 ? L"未建立" : L"—");
            return;
        }
        const auto label = window.VideoStatus(true);
        const auto codec = label.substr(0, label.find(L'-'));
        const auto video = window.VideoStatus();
        const auto first = video.find(L'-'), last = video.rfind(L'-');
        const auto decode = video.substr(0, first);
        if (mode == DetailMode::Pipeline) {
            const auto size = window.DesktopSize();
            const auto copies = d.copies - last_.copies;
            const auto pixels = d.pixels - last_.pixels;
            const auto version = d.gfxVersion;
            const auto gfx = version ? L"  ·  GFX " + std::to_wstring(version >> 16) + L"." +
                                      std::to_wstring((version >> 8) & 255) : L"";
            row(L"最近图像命令", (codec.empty() ? L"GDI" : codec) + gfx);
            row(L"分辨率", std::to_wstring(size.cx) + L" × " + std::to_wstring(size.cy));
            row(L"画面更新 / 快照", rate(d.updates-last_.updates) + L" / " + rate(copies) + L" 次/s");
            row(L"平均更新矩形占比", pixels ? Number(100.0*(d.area-last_.area)/pixels,L"%") : L"—");
            row(L"平均快照耗时", Avg(d.copyMs-last_.copyMs, copies));
            row(L"内存复制速率", seconds > 0 ? Bytes((d.copied-last_.copied)/seconds) + L"/s" : L"—");
            row(L"全帧复制", rate(d.full-last_.full) + L" 次/s");
            row(L"帧池占用", d.bufferBytes ? Bytes(d.bufferBytes) : L"—");
        } else if (mode == DetailMode::Decode) {
            row(L"最近视频解码", decode);
            row(L"最近图像命令", codec.empty() ? L"GDI" : codec);
            row(L"视频解码偏好", d.preferHardware ? L"优先硬解" : L"软件解码");
            row(L"解码状态", decode == L"暂无视频" ? L"尚未收到 H.264 / H.265" :
                d.preferHardware && decode.starts_with(L"软解") ? L"硬解未启用，已回退" :
                decode.starts_with(L"未知") ? L"解码器未报告状态" : L"已收到视频帧");
            row(L"视频解码样本数", std::to_wstring(d.decodes));
            row(L"平均视频解码", Avg(d.decodeTotalMs, d.decodes));
            row(L"峰值视频解码", d.decodes ? Number(d.decodeMaxMs, L" ms", 2) : L"—");
            row(L"平均图像命令耗时", Avg(d.gfxMs-last_.gfxMs, d.commands-last_.commands));
        } else if (mode == DetailMode::Encoding) {
            const auto& cur = d.encoding;
            const auto& old = last_.encoding;
            const auto cmds = cur.commands-old.commands;
            const auto bytes = cur.bytes-old.bytes;
            const auto qps = cur.qpCount-old.qpCount;
            row(L"最近视频解码", decode);
            row(L"首选编码", d.preferHevc ? L"H.265" : L"H.264");
            row(L"视频净码率", seconds > 0 ? Number(8.0 * bytes / seconds / 1e6, L" Mbps", 3) : L"—");
            row(L"每条命令视频量", cmds ? Bytes(double(bytes)/cmds) : L"—");
            row(L"视频流段数", rate(cur.streams-old.streams) + L" 段/s");
            row(L"编码区域数", rate(cur.regions-old.regions) + L" 个/s");
            row(L"区域抽样平均 QP", qps ? Number(double(cur.qpSum-old.qpSum)/qps) : L"—");
        } else if (mode == DetailMode::Frames) {
            const auto painted = d.painted-last_.painted;
            const auto n = d.intervalCount;
            std::sort(d.intervals.begin(), d.intervals.begin()+n);
            row(L"实际显示", last == std::wstring::npos ? L"—" : video.substr(last+1));
            row(L"本地帧率上限", std::to_wstring(d.fpsLimit) + L" FPS");
            row(L"GFX 接收帧率", d.gfx ? rate(d.gfx-last_.gfx) + L" FPS" : L"—");
            row(L"调度覆盖", rate(d.dropped-last_.dropped) + L" 帧/s");
            row(L"帧间隔 P95 / 最大", n ? Number(d.intervals[(n*95-1)/100]) + L" / " +
                Number(d.intervals[n-1], L" ms") : L"—");
            row(L"平均等待绘制", Avg(d.queueMs-last_.queueMs, painted));
            row(L"平均绘制耗时", Avg(d.paintMs-last_.paintMs, painted));
        }
    }
    static LRESULT CALLBACK Proc(HWND hwnd, HEXDUI dui, INT msg, WPARAM w, LPARAM, LRESULT* result) {
        if (msg == WM_NCHITTEST || msg == WM_MOUSEACTIVATE) {
            *result = msg == WM_NCHITTEST ? HTTRANSPARENT : MA_NOACTIVATE;
            return 1;
        }
        if (msg != WM_ERASEBKGND) return 0;
        auto* tip = reinterpret_cast<PerformanceTip*>(Ex_DUIGetLong(dui, ENGINE_LONG_LPARAM));
        const auto canvas = static_cast<HEXCANVAS>(w);
        if (tip && canvas) {
            RECT area{};
            GetClientRect(hwnd, &area);
            tip->Render(canvas, area);
        }
        *result = 1;
        return 1;
    }
    void Render(HEXCANVAS canvas, const RECT& area) {
        _canvas_clear(canvas, 0);
        HEXBRUSH brush = _brush_create(ExARGB(255,255,255,255));
        _canvas_fillroundedrect(canvas, brush, 0, 0, area.right, area.bottom, 10, 10);
        _brush_destroy(brush);
        const HEXFONT font = _font_createfromfamily(L"Microsoft YaHei UI", 14, 0);
        const HEXFONT heading = _font_createfromfamily(L"Microsoft YaHei UI", 14, FONT_STYLE_BOLD);
        constexpr UINT flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
        _canvas_drawtext(canvas, heading, ExARGB(37,99,235,255), title_.c_str(), -1, flags, 15,5,width-15,36);
        int y = 39;
        for (const auto& [name,value] : rows_) {
            _canvas_drawtext(canvas, font, ExARGB(100,116,139,255), name.c_str(), -1, flags, 15,y,139,y+line);
            _canvas_drawtext(canvas, font, ExARGB(15,23,42,255), value.c_str(), -1, flags|DT_RIGHT,139,y,width-15,y+line);
            y += line;
        }
        _font_destroy(heading);
        _font_destroy(font);
    }
public:
    HWND Window() const { return popup_; }
    std::uintptr_t session = 0;
    DetailMode mode = DetailMode::Closed;
    HWND source = nullptr;
    void Close(RdpWindowSession* window) {
        if (window) window->SetDetails(DetailMode::Closed);
        session = 0;
        mode = DetailMode::Closed;
        if (popup_) DestroyWindow(popup_);
        popup_ = nullptr;
        sampled_ = 0;
        last_ = {};
    }
    bool Open(HWND owner, RECT anchor, DetailMode type, std::uintptr_t id,
              RdpWindowSession& window, const std::wstring& name) {
        MapWindowPoints(owner,nullptr,reinterpret_cast<POINT*>(&anchor),2);
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&info);
        mode = type;
        title_ = std::wstring(Heading(mode)) + L"   ·   " + name;
        window.SetDetails(mode);
        Refresh(window);
        const int height = 48 + static_cast<int>(rows_.size()) * line;
        const auto& work = info.rcWork;
        const int x = std::clamp<LONG>(IsNetworkDetail(type) ? anchor.right+12 : anchor.left,
                                      work.left,std::max(work.left,work.right-width));
        const int y = std::clamp<LONG>(IsNetworkDetail(type) ? anchor.top : anchor.bottom+6,
                                      work.top,std::max(work.top,work.bottom-height));
        popup_ = Ex_WndCreate(owner, L"Ex_DirectUI", L"", x, y, width, height,
                              WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        if (!popup_) { Close(&window); return false; }
        const auto dui = Ex_DUIBindWindowEx(popup_, 0, WINDOW_STYLE_NOSHADOW | WINDOW_STYLE_DIRECT_BACKGROUND,
                                             reinterpret_cast<LPARAM>(this), Proc);
        if (!dui) { Close(&window); return false; }
        source = owner;
        session = id;
        Ex_DUISetLong(dui, ENGINE_LONG_CRBKG, 0);
        SetWindowPos(popup_, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        UpdateWindow(popup_);
        return true;
    }
    void Refresh(RdpWindowSession& window) {
        const auto now = GetTickCount64();
        const bool waitingForTcp = IsNetworkDetail(mode) && !last_.tcp;
        if (sampled_ && now-sampled_ < (waitingForTcp ? 250u : 1000u)) return;
        auto d = window.ReadDetails();
        auto previous = std::move(rows_);
        rows_.clear();
        rows_.reserve(8);
        BuildRows(window, d, sampled_ ? (now-sampled_)/1000.0 : 0);
        const bool changed = !sampled_ || rows_ != previous;
        sampled_ = now;
        last_ = d;
        if (changed && popup_) {
            Ex_DUISetLong(Ex_DUIFromWindow(popup_), ENGINE_LONG_CRBKG, 0);
            InvalidateRect(popup_, nullptr, FALSE);
        }
    }
};
} // namespace remote

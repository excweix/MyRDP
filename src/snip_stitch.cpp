// SPDX-License-Identifier: GPL-3.0-only
// Native port of AirSnip 1.2.2 longshot/{stitch,engine}. Input is top-down BGRX.
#include "snip_image.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#include <new>

namespace {
struct Row {
    std::array<uint64_t,8> sig;
    // Sparse colour samples distinguish narrow text columns from the unchanged background.
    std::array<uint32_t,32> samples{};
    bool info;
    bool closeTo(const Row& b) const {
        int different=0;
        for (size_t i=0;i<samples.size();++i) {
            for (unsigned shift : {0u,8u,16u}) {
                int delta=int((samples[i]>>shift)&255)-int((b.samples[i]>>shift)&255);
                if (std::abs(delta)>9) {
                    if (++different>1) return false; // tolerate a narrow scrollbar
                    break;
                }
            }
        }
        return true;
    }
    bool matches(const Row& b, bool tolerant=false) const {
        if (tolerant) return closeTo(b);
        int same = 0;
        for (int i=0;i<8;i++) same += sig[i]==b.sig[i];
        if (same==8) return true;
        if (same<5) return false;
        // A fixed sidebar may differ, but five identical blank blocks alone prove nothing.
        uint64_t first=0;
        bool have=false;
        for (int i=0;i<8;++i) if (sig[i]==b.sig[i]) {
            if (have && first!=sig[i]) return true;
            first=sig[i];
            have=true;
        }
        return closeTo(b);
    }
};
using Rows = std::vector<Row>;

Rows signs(const Image& frame) {
    Rows rows(frame.height);
    for (int y=0;y<frame.height;y++) {
        auto p = frame.data+y*frame.width;
        for (int k=0;k<8;k++) {
            uint64_t hash = 0xcbf29ce484222325ULL;
            int end = (k+1)*frame.width/8;
            for (int x=k*frame.width/8;x<end;x+=4) {
                uint64_t pair = p[x]&0xffffff;
                if (x+1<end) pair |= uint64_t(p[x+1]&0xffffff)<<32;
                hash = (hash^pair)*0x100000001b3ULL;
            }
            rows[y].sig[k] = hash;
        }
        for (int i=0;i<32;++i) rows[y].samples[i]=p[(2*i+1)*frame.width/64];
        rows[y].info = !y || rows[y-1].sig!=rows[y].sig;
    }
    return rows;
}

constexpr int failed = INT_MAX;
int locate(const Rows& a,const Rows& b,int top,int bottom,bool tolerant=false) {
    int h = int(a.size())-top-bottom;
    if (h<8) return failed;
    std::vector<int> prefix(h+1);
    for (int i=0;i<h;i++) prefix[i+1]=prefix[i]+(tolerant ? (i && !a[top+i].closeTo(a[top+i-1])) : a[top+i].info);
    float best=-1, need=.6f;
    int shift=0;
    const int limit=std::max(1,h-std::max(8,h/5));
    for (int dir : {1,-1}) {
        for (int n=dir>0?0:1;n<=limit;n++) {
            int x=dir>0?n:0, y=dir>0?0:n;
            int total=prefix[x+h-n]-prefix[x], good=0, left=total;
            if (total<6) {
                if (!n) {
                    for (int i=0;i<h;i++) good+=a[top+i].matches(b[top+i]);
                    if (good>=.6f*h) return 0;
                }
                continue;
            }
            for (int i=0;i<h-n;i++) {
                auto& row=a[top+x+i];
                if (prefix[x+i+1]==prefix[x+i]) continue;
                --left;
                if (row.matches(b[top+y+i],tolerant)) ++good;
                else if (n && good+left<need*total) break;
            }
            if (left) continue;
            float score=float(good)/total;
            if (score>best+.02f) {
                best=score;
                shift=dir*n;
                if (n) need=std::min(1.f,best+.02f);
                if (best>=.98f) return shift;
            }
        }
    }
    return best<.6f ? failed : shift;
}

struct Mask { int from,to; uint32_t color; };
uint32_t background(const Image& b,int start,int end,int top,int bottom) {
    uint32_t colors[8]{};
    int counts[8]{},used=0;
    for (int y=top;y<b.height-bottom;y++) for (int x=start;x<end;x++) {
        uint32_t c=b.data[y*b.width+x];
        int k=0;
        while (k<used && colors[k]!=c) ++k;
        if (k==8) return b.data[top*b.width+(end<b.width?end:std::max(0,start-1))];
        if (k==used) colors[used++]=c;
        ++counts[k];
    }
    return colors[std::max_element(counts,counts+used)-counts];
}
std::vector<Mask> sticky(const std::vector<uint32_t>& prev,const Image& b,int top,int bottom) {
    std::vector<Mask> masks;
    int start=-1, masked=0, w=b.width;
    for (int x=0;x<=w;x++) {
        int changed=0;
        bool varied=false;
        if (x<w) for (int y=top;y<b.height-bottom;y++) {
            int i=y*w+x;
            changed+=prev[i]!=b.data[i];
            varied|=b.data[i]!=b.data[top*w+x];
        }
        if (varied && changed<=std::max(2,(b.height-top-bottom)/50)) {
            if (start<0) start=x;
        } else if (start>=0) {
            if (x-start>=8) {
                masks.push_back({start,x,background(b,start,x,top,bottom)});
                masked+=x-start;
            }
            start=-1;
        }
    }
    if (masked*2>w) masks.clear();
    return masks;
}
}

struct Stitch {
    Rows prev;
    std::vector<uint32_t> pixels;
    std::vector<Mask> masks;
    std::vector<int> segments;
    int top=0,bottom=0,capacity=0,tries=0,changed=0;
    bool fixed=false;
};

void stitch_free(Stitch *state) { delete state; }

DWORD stitch_push(Stitch **handle,Image *out,const Image *frame) try {
    if (!handle || !out || !frame || !out->data || !frame->data || out->width!=frame->width ||
        out->height<frame->height || frame->height<=0 || frame->width<=0) return ERROR_INVALID_PARAMETER;
    GdiFlush();
    int w=frame->width,h=frame->height;
    if (!*handle) *handle=new Stitch;
    auto& s=**handle;
    if (s.prev.empty()) {
        s.pixels.assign(out->data,out->data+w*h);
        Image first=*frame;
        first.data=s.pixels.data();
        s.prev=signs(first);
        s.capacity=out->height;
    }
    if (s.pixels.size()!=size_t(w)*h || s.prev.size()!=size_t(h)) return ERROR_INVALID_PARAMETER;
    if (!memcmp(s.pixels.data(),frame->data,size_t(w)*h*4)) {
        s.changed=0;
        return ERROR_NO_MORE_ITEMS;
    }
    Rows next=signs(*frame);
    int delta=failed;
    if (!s.fixed) {
        int t=0,b=0;
        while (t<h && s.prev[t].matches(next[t])) ++t;
        while (b<h-t && s.prev[h-1-b].matches(next[h-1-b])) ++b;
        if (t<8) t=0;
        if (b<8) b=0;
        if ((t||b) && t<=h/3 && b<=h/3) {
            delta=locate(s.prev,next,t,b);
            if (delta!=failed && delta) { s.top=t; s.bottom=b; }
        }
    }
    if (delta==failed || !delta) delta=locate(s.prev,next,s.top,s.bottom);
    if (delta==failed) {
        int t=s.top,b=s.bottom;
        if (!s.fixed) {
            while (t<h && s.prev[t].closeTo(next[t])) ++t;
            while (b<h-t && s.prev[h-1-b].closeTo(next[h-1-b])) ++b;
            if (t+b==h) return ERROR_NO_MORE_ITEMS;
            if (t<8 || t>h/3) t=0;
            if (b<8 || b>h/3) b=0;
        }
        delta=locate(s.prev,next,t,b,true);
        if (delta!=failed && delta) { s.top=t; s.bottom=b; }
    }
    if (delta==failed) {
        int changed=0;
        for (int i=0;i<h;i++) changed+=!s.prev[i].matches(next[i]);
        s.changed=changed>.3f*h?s.changed+1:0;
        return ERROR_INVALID_DATA;
    }
    s.changed=0;
    if (!delta) return ERROR_NO_MORE_ITEMS;
    s.fixed=true;
    int n=std::abs(delta), height=out->height+n;
    int maxHeight=std::min(32767,67108864/w);
    if (height>maxHeight || height-s.top-s.bottom>30000) return ERROR_FILE_TOO_LARGE;
    if (s.masks.empty() && s.tries<3 && n>=16) {
        ++s.tries;
        s.masks=sticky(s.pixels,*frame,s.top,s.bottom);
    }
    if (height>s.capacity) {
        Image larger{};
        int capacity=std::min(maxHeight,std::max(height,s.capacity+s.capacity/2));
        DWORD error=image_create(&larger,w,capacity);
        if (error) return error;
        memcpy(larger.data,out->data,size_t(w)*out->height*4);
        larger.height=out->height;
        image_free(out);
        *out=larger;
        s.capacity=capacity;
    }
    s.segments.push_back(delta);
    int pos=delta<0?s.top:out->height-s.bottom;
    int source=delta<0?s.top:h-s.bottom-n;
    memmove(out->data+(pos+n)*w,out->data+pos*w,size_t(out->height-pos)*w*4);
    memcpy(out->data+pos*w,frame->data+source*w,size_t(n)*w*4);
    for (const auto& m:s.masks) for (int y=pos;y<pos+n;y++)
        std::fill(out->data+y*w+m.from,out->data+y*w+m.to,m.color);
    out->height=height;
    s.prev.swap(next);
    memcpy(s.pixels.data(),frame->data,size_t(w)*h*4);
    return ERROR_SUCCESS;
} catch (const std::bad_alloc&) { return ERROR_NOT_ENOUGH_MEMORY; }

BOOL stitch_transparent(const Stitch *s) { return s && s->changed>=4; }
BOOL stitch_undo(Stitch *s,Image *out) {
    if (!s || s->segments.empty()) return FALSE;
    int delta=s->segments.back(), n=std::abs(delta);
    s->segments.pop_back();
    int pos=delta<0?s->top:out->height-s->bottom-n;
    GdiFlush();
    out->height-=n;
    memmove(out->data+pos*out->width,out->data+(pos+n)*out->width,size_t(out->height-pos)*out->width*4);
    return TRUE;
}

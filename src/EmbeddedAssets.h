#pragma once
#include <cstddef>

// 由 assets/icons 生成，仅作独立运行时的内嵌兜底；存在外部图标文件时优先使用文件。
struct EmbeddedIcon { const wchar_t* name; const char* data; };
inline const EmbeddedIcon kEmbeddedIcons[] = {
    {L"about", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="12" cy="12" r="8.8"/>
  <path d="M12 11v5"/>
  <circle cx="12" cy="7.7" r="1.05" fill="#475569" stroke="none"/>
</svg>
)SVGICON"},
    {L"alert", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="12" cy="12" r="8.8"/>
  <path d="M12 7.5v5.5"/>
  <circle cx="12" cy="16.6" r="1.05" fill="#475569" stroke="none"/>
</svg>
)SVGICON"},
    {L"check", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 12.5l4.5 4.5L19 7.5"/>
</svg>
)SVGICON"},
    {L"chevron-down", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 9.5l6 6 6-6"/>
</svg>
)SVGICON"},
    {L"chevron-left", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
  <path d="M14.5 6l-6 6 6 6"/>
</svg>
)SVGICON"},
    {L"chevron-right", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9.5 6l6 6-6 6"/>
</svg>
)SVGICON"},
    {L"close", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 6l12 12"/>
  <path d="M18 6L6 18"/>
</svg>
)SVGICON"},
    {L"cloud", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <path d="M7.5 18.5a4.5 4.5 0 0 1-.9-8.9A6 6 0 0 1 18 10.3a4.1 4.1 0 0 1-.6 8.2H7.5z"/>
</svg>
)SVGICON"},
    {L"database", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <ellipse cx="12" cy="6.5" rx="7" ry="2.8"/>
  <path d="M5 6.5v11c0 1.55 3.13 2.8 7 2.8s7-1.25 7-2.8v-11"/>
  <path d="M5 12c0 1.55 3.13 2.8 7 2.8s7-1.25 7-2.8"/>
</svg>
)SVGICON"},
    {L"edit", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 20l1-4L16.5 4.5a2.12 2.12 0 0 1 3 3L8 19l-4 1z"/>
  <path d="M14.5 6.5l3 3"/>
</svg>
)SVGICON"},
    {L"eye", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <path d="M2.5 12s3.5-6 9.5-6 9.5 6 9.5 6-3.5 6-9.5 6-9.5-6-9.5-6z"/>
  <circle cx="12" cy="12" r="2.5"/>
</svg>
)SVGICON"},
    {L"eye-off", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <path d="M3 3l18 18"/>
  <path d="M10.6 6.2A10.8 10.8 0 0 1 12 6c6 0 9.5 6 9.5 6a16 16 0 0 1-3.1 3.7"/>
  <path d="M6.2 6.8C3.8 8.4 2.5 12 2.5 12s3.5 6 9.5 6c1.2 0 2.3-.2 3.3-.6"/>
</svg>
)SVGICON"},
    {L"folder", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <path d="M3.5 7.5a2 2 0 0 1 2-2h4l2 2.3h7a2 2 0 0 1 2 2v8.2a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z"/>
</svg>
)SVGICON"},
    {L"laptop", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <rect x="5.5" y="5.5" width="13" height="9.5" rx="1.5"/>
  <path d="M3.5 18.5h17"/>
  <path d="M8 18.5l.6-3.5"/>
  <path d="M16 18.5l-.6-3.5"/>
</svg>
)SVGICON"},
    {L"lock", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <rect x="5" y="10.5" width="14" height="10" rx="2.2"/>
  <path d="M8 10.5V8a4 4 0 0 1 8 0v2.5"/>
</svg>
)SVGICON"},
    {L"logo",
#include "AppLogo.inc"
    },
    {L"maximize", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6.5 6.5h11v11h-11z"/>
</svg>
)SVGICON"},
    {L"fullscreen", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <path d="M8 3H3v5M3 3l6 6M16 3h5v5M21 3l-6 6M8 21H3v-5M3 21l6-6M16 21h5v-5M21 21l-6-6"/>
</svg>
)SVGICON"},
    {L"fullscreen_exit", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9 3v6H3M3 3l6 6M15 3v6h6M21 3l-6 6M9 21v-6H3M3 21l6-6M15 21v-6h6M21 21l-6-6"/>
</svg>
)SVGICON"},
    {L"disconnect", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2.1" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9.5 4H6.6C5.2 4 4 5.2 4 6.6v10.8C4 18.8 5.2 20 6.6 20h2.9"/>
  <path d="M15.5 8.2L19.3 12l-3.8 3.8"/>
  <path d="M19.2 12H9.2"/>
</svg>
)SVGICON"},
    {L"grab", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
  <path d="M18 11V6a2 2 0 0 0-2-2a2 2 0 0 0-2 2"/>
  <path d="M14 10V4a2 2 0 0 0-2-2a2 2 0 0 0-2 2v2"/>
  <path d="M10 10.5V6a2 2 0 0 0-2-2a2 2 0 0 0-2 2v8"/>
  <path d="M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.86-5.99-2.34l-3.6-3.6a2 2 0 0 1 2.83-2.82L7 15"/>
</svg>
)SVGICON"},
    {L"minimize", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 12h12"/>
</svg>
)SVGICON"},
    {L"plus", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 5v14"/>
  <path d="M5 12h14"/>
</svg>
)SVGICON"},
    {L"power", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 3v9"/>
  <path d="M18.36 6.64a9 9 0 1 1-12.73 0"/>
</svg>
)SVGICON"},
    {L"refresh", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M21 12a9 9 0 1 1-9-9c2.52 0 4.93 1 6.74 2.74L21 8"/>
  <path d="M21 3v5h-5"/>
</svg>
)SVGICON"},
    {L"remote", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <rect x="2.5" y="4" width="19" height="13" rx="2.5"/>
  <path d="M8 20.5h8"/>
  <path d="M12 17v3.5"/>
</svg>
)SVGICON"},
    {L"restore", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9 9V6.5h8.5V15H15"/>
  <path d="M6.5 9H15v8.5H6.5z"/>
</svg>
)SVGICON"},
    {L"server", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="4.5" width="16" height="6" rx="1.5"/>
  <rect x="4" y="13.5" width="16" height="6" rx="1.5"/>
  <path d="M7.5 7.5h.01"/>
  <path d="M7.5 16.5h.01"/>
  <path d="M11.5 7.5h5"/>
  <path d="M11.5 16.5h5"/>
</svg>
)SVGICON"},
    {L"settings", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">
  <line x1="3.5" y1="6" x2="7" y2="6"/>
  <circle cx="9" cy="6" r="2"/>
  <line x1="11" y1="6" x2="20.5" y2="6"/>
  <line x1="3.5" y1="12" x2="13" y2="12"/>
  <circle cx="15" cy="12" r="2"/>
  <line x1="17" y1="12" x2="20.5" y2="12"/>
  <line x1="3.5" y1="18" x2="5.5" y2="18"/>
  <circle cx="7.5" cy="18" r="2"/>
  <line x1="9.5" y1="18" x2="20.5" y2="18"/>
</svg>
)SVGICON"},
    {L"sidebar", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#202116" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <rect x="3.2" y="4.2" width="17.6" height="15.6" rx="2.8"/>
  <path d="M9.2 4.2v15.6"/>
</svg>
)SVGICON"},
    {L"sidebar_open", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#202116" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <rect x="3.2" y="4.2" width="17.6" height="15.6" rx="2.8"/>
  <path d="M9.2 4.2 H6 A2.8 2.8 0 0 0 3.2 7 V17 A2.8 2.8 0 0 0 6 19.8 H9.2 Z" fill="#202116" stroke="none"/>
</svg>
)SVGICON"},
    {L"signal", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 19v-3"/>
  <path d="M9.3 19v-7"/>
  <path d="M14.6 19v-11"/>
  <path d="M20 19V5"/>
</svg>
)SVGICON"},
    {L"transfer", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round">
  <path d="M8 20V4"/>
  <path d="M4.5 7.5L8 4l3.5 3.5"/>
  <path d="M16 4v16"/>
  <path d="M12.5 16.5L16 20l3.5-3.5"/>
</svg>
)SVGICON"},
    {L"trash", R"SVGICON(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#475569" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 7h16"/>
  <path d="M9.5 7V5.2c0-.66.54-1.2 1.2-1.2h2.6c.66 0 1.2.54 1.2 1.2V7"/>
  <path d="M6.4 7l.9 11.4c.07.9.82 1.6 1.72 1.6h5.96c.9 0 1.65-.7 1.72-1.6L17.6 7"/>
  <path d="M10 11v5.2"/>
  <path d="M14 11v5.2"/>
</svg>
)SVGICON"},
};

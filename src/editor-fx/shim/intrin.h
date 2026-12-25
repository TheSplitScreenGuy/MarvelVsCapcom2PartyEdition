#pragma once
inline unsigned __popcnt16(unsigned short v) { return unsigned(__builtin_popcount(v)); }

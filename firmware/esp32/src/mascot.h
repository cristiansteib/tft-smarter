// The Claude Code mascot: the little terra cotta creature (a 12x8 body, two tall eyes, arms, four legs), drawn as
// crisp blocks on its own 16x10 grid at any size, with moods: sleepy, happy, focused, worried, angry. Each mood has its
// face and its movement (and two for a session: idle, awake between turns; waiting, a hand up for the user), and all of them breathe, blink and glance around, never quite in step (seed).
#pragma once
#include "gfx.h"

enum class Mood : uint8_t { Sleepy, Happy, Focused, Worried, Angry, Idle, Waiting };

// cx: its middle; feet: where its feet stand; u: pixels a grid unit (16u wide, 10u tall).
void mascot(Spr &s, int ox, int oy, int cx, int feet, int u, uint16_t color, Mood mood, uint32_t seed);

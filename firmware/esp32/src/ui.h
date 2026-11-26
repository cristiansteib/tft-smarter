// The screens: what is drawn, how it moves, and what a touch does. Runs on core 1.
#pragma once
void uiBegin();
void uiFrame();   // one frame: read the model, take touches, step the animations, repaint what changed

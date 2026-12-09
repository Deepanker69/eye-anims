#pragma once
// Shared by eye_hub.ino and ui.ino (the drawing code). Icon ids are plain ints: the Arduino prototype generator
// would put function prototypes above an enum declared in the sketch.
#define W_ SSD1306_WHITE
#define B_ SSD1306_BLACK

#define IC_EYES 0
#define IC_CLOCK 1          // clock with a little sun: "Clock & Weather"
#define IC_GAMES 2
#define IC_INFO 3
#define IC_FLAPPY 4
#define IC_DINO 5
#define IC_CLOUDGAME 6
#define IC_BACK 7
#define IC_CLAUDE 8
#define IC_POWER 9          // battery with a bolt
#define IC_WIFI 10
#define IC_PET 12           // paw print
#define IC_FOCUS 13         // tomato timer
#define IC_BT 11       // Claude usage: a little sparkle

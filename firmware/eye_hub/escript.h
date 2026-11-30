#pragma once
// EyeScript VM: runs cloud games (.eyg files made by tools/eyescript.py) inside a sandbox.
//
// Safety model: a game file is untrusted input. esLoad() validates the whole file before anything runs
// (structure, CRC, every instruction and operand, jumps stay inside their function), and the VM checks the
// stack, call depth, array indexes and division at run time, and stops a call after ES_BUDGET instructions so
// a stuck loop cannot freeze the robot. A game can only draw on the screen and read the touch sensor.
//
// This file and escript.cpp do not depend on Arduino: the host supplies drawing/input through esHostNative().
// The format and opcode numbers are a contract with tools/eyescript.py - change both together.
#include <stdint.h>
#include <stddef.h>

#define ES_FORMAT_VERSION 1
#define ES_HEADER_SIZE 40
#define ES_TITLE_LEN 16
#define ES_MAX_FILE (32 * 1024)
#define ES_MAX_CODE (24 * 1024)
#define ES_MAX_GLOBALS 1024
#define ES_MAX_ARRAYS 64
#define ES_MAX_ARRAY_CELLS 4096
#define ES_MAX_FUNCS 256
#define ES_MAX_STRINGS 256
#define ES_MAX_STRING_LEN 64
#define ES_MAX_SPRITES 64
#define ES_MAX_PARAMS 15
#define ES_STACK 256
#define ES_CALL_DEPTH 32
#define ES_BUDGET 200000L
#define ES_NO_FUNC 0xFFFF

enum EsErr : uint8_t {
  ES_OK = 0, ES_BAD_FILE = 1, ES_BAD_CODE = 2, ES_STACK_OVER = 3, ES_STACK_UNDER = 4, ES_CALL_DEEP = 5,
  ES_INDEX = 6, ES_DIV_ZERO = 7, ES_TOO_SLOW = 8, ES_NO_MEMORY = 9
};
enum EsStatus : uint8_t { ES_DONE = 0, ES_GAMEOVER = 1, ES_ERROR = 2 };

// Native function ids (position in tools/eyescript.py NATIVES).
enum EsNative : uint8_t {
  N_CLS, N_PIXEL, N_LINE, N_RECT, N_FRECT, N_CIRCLE, N_FCIRCLE, N_TRI, N_FTRI, N_TEXT, N_NUM, N_CTEXT, N_DRAW, N_GETPX,
  N_TAP, N_DOWN, N_MS, N_FRAME, N_RND, N_SEED, N_SIN, N_COS, N_ABS, N_MIN, N_MAX, N_CLAMP, N_SQRT, N_HIT, N_GAMEOVER,
  N_BEST, N_PRINT, N_COUNT
};

struct EsFunc { uint16_t entry; uint8_t nparams, nlocals; };
struct EsArray { uint16_t off, len; };
struct EsBlob { const uint8_t *p; uint8_t a, b; };   // string: p,len=a ; sprite: p,w=a,h=b

struct EsVm {
  // program (points into the caller's file buffer, which must stay alive while the VM is used)
  const uint8_t *code = nullptr;
  uint16_t codeLen = 0, nglobals = 0, narrays = 0, nfuncs = 0, nstrings = 0, nsprites = 0;
  uint16_t initFn = ES_NO_FUNC, updateFn = 0;
  uint8_t fps = 30;
  char title[ES_TITLE_LEN + 1] = {0};
  EsFunc *funcs = nullptr;
  EsArray *arrays = nullptr;
  EsBlob *strings = nullptr, *sprites = nullptr;
  // state
  int32_t *globals = nullptr, *cells = nullptr, *stack = nullptr;
  uint16_t ncells = 0;
  uint32_t rng = 0x2545F491u;
  int32_t frame = 0;
  // results of the last call
  uint8_t err = ES_OK;
  uint16_t errPc = 0;
  bool gameover = false;
  int32_t score = 0;
  void *host = nullptr;        // passed back to esHostNative
};

// Validates `data` and prepares `vm` (allocates its memory). Returns ES_OK, ES_BAD_FILE, ES_BAD_CODE or ES_NO_MEMORY.
// On ES_BAD_CODE, vm.errPc is the offending instruction.
uint8_t esLoad(EsVm &vm, const uint8_t *data, size_t len);
void esFree(EsVm &vm);
void esReset(EsVm &vm);                     // zero all variables, frame = 0
EsStatus esCall(EsVm &vm, uint16_t fn);     // run one function to its end
EsStatus esStart(EsVm &vm);                 // esReset + global initial values + init()
EsStatus esUpdate(EsVm &vm);                // frame++ and update()
const char *esErrName(uint8_t err);
uint32_t esCrc32(const uint8_t *p, size_t n);

// Supplied by the host: drawing, input, ms, best, print. `a` holds the arguments.
int32_t esHostNative(EsVm &vm, uint8_t id, const int32_t *a);

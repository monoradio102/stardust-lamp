// 星屑灯 v2 (GM_hosikuzu_v2) firmware for the ATtiny3217 at 3.3 V.
// Version: FW_VERSION below; what changed in each version is in CHANGELOG.md next to this file.
// Circuit: design/stardust_v2_circuit.md, pins: design/stardust_v2_pins.md. Ported from the v1 firmware
// (firmware/stardust, 1.6.0): same serial commands and log columns, so the v1 monitor tools keep working.
//
// Arduino IDE / arduino-cli + megaTinyCore 2.6:
//   megaTinyCore:megaavr:atxy7:chip=3217,clock=8internal,millis=timera,bodvoltage=2v6,bodmode=enabled
//   Clock 8 MHz internal (the MFR part is rated for 8 MHz at 3.3 V), millis()/micros() timer TCA0
//   <- TCD0 must stay free for the HV drive, TCB0 / TCB1 for the FADE / BRIGHT PWM.
//   Programmer "SerialUPDI - 230400 baud". Slide SW1 to PROG to upload, back to RUN for the serial monitor.
//
// Serial (RUN side of SW1): 115200 baud, newline. The CH340's RX and TX share one wire with PB2,
// so USART0 runs half duplex (open drain + loopback).
//   hv <V>              high voltage target, 0 = off (starts at 0 until saved with "save")
//   mode cosmic|rad|digital
//   win <us>            coincidence window for the MCU's own count (digital mode, log column C)
//   dead <us>           per-tube dead time for the MCU's count (repeat pulses after a discharge)
//   log <s>             log interval
//   kick <ms>           light the lamp from the MCU: KICK pulls both pulse lines low, like a real coincidence
//   drain               empty the glow capacitor at once
//   bright <0-65280>    BRIGHT PWM duty x 256 (dithered): 0 = brightest (about 17 mA, also what you get with the MCU
//                       stopped), 65280 = dimmest (about 0.2 mA with R84 10 k). Not linear: the Web page maps it
//   fade <0-65280>      FADE PWM duty x 256 (dithered): 0 = longest afterglow (tau about 12.5 s), 65280 = shortest
//                       (about 0.1 s with R78 47 k); tau ~ 47k x 2.2uF / duty
//   hvon <counts>       HV drive: 0 = steady 31 kHz with the on-time regulated; otherwise pulse drive with a
//                       fixed on-time of <counts> x 125 ns (v1 counted 50 ns: v1's 300 = 15 us is 120 here)
//   keep <s> <ms>       keep-alive load for power banks: <ms> of about 100 mA every <s> seconds, not within 3 s
//                       after the lamp lit unless 3 s late (0 = off). <ms> up to the interval = always on (the two 1206 get hot)
//   ev on|off           print "e,A" / "e,B" for every hit and "e,C" for every coincidence (not saved)
//   dt on|off           print "dt,<us>" for every A-B pair closer than DT_MAX_US (tB - tA; not saved)
//   sweep <from> <to> <step> <s>   plateau scan: counts per tube at each voltage
//   probe               check the board's chips: RTC, barometer, flash
//   baro [coef]         pressure (hPa) and temperature (deg C); coef also prints the calibration coefficients
//   rec                 how many minute records are in the flash, the coincidences of the lamp's whole life
//                       ("hits N", or "hits counting" for a while after start-up), and the newest record
//   dump [n|all]        the last n records as CSV (oldest first); all = every record
//   recerase            erase the whole flash (the records)
//   resume              restart the HV after the tube watch stopped it (the mode button does the same then)
//   watch on|off        the tube watch (stops the HV when a tube goes silent or discharges continuously)
//   fill on|off         cosmic: the MCU tops the glow up on each coincidence (on) or leaves it to the hardware
//   learn reset         forget the learned count rates (after changing tubes)
//   serial [set <sn> [force]]   the serial number in USERROW (kept through chip erase) and the chip's ID
//   diag                one support line (serial, rates, learned r, faults) plus the last 10 faults
//   get                 every setting in one machine-readable line (cfg,...)
//   dose <uSv/h per CPM>   factor for the rough dose shown on the Web page (default 0.0066)
//   test [<bright> <fade>]   preview the look: a full flash like a coincidence; with values, flashes with those
//                       (a preset to try) and goes back to the settings once the glow is gone
//   pre                 list the brightness presets: "pre,<i>,<bright>,<fade>,<at>,<name>" then "# pre <cur>/<n>"
//   pre <i>             switch to preset i (as the button does)
//   pre <i> <bright> <fade> <at> <name>   set preset i, or add one with i = n (up to PRE_MAX). <at> = minutes after
//                       midnight when it switches on by itself (-1 = never). <name> UTF-8, up to PRE_NAME bytes
//   pre del <i>         remove preset i (one always stays)
//   default             every setting and the presets back to the shipping values (then "save" keeps them)
//   rtc [YYYY-MM-DD HH:MM:SS]   set the RTC (then probe shows it)
//   status | save | version      (presets and the one in use are kept at once; save keeps the settings)
//
// Mode button: a short press steps to the next brightness preset (the lamp flashes once at the new brightness);
// held for 1 s it switches cosmic / rad (1 or 2 flashes). With a fault blinking, any press restarts the HV.
//
// Modes (the hardware PNP stack lights the lamp on every A+B overlap in all modes):
//   cosmic   MCU counts and (fill on) tops the glow up on each coincidence with KICK; OUT pulses on each
//   rad      every single hit lights the lamp like a coincidence does (the same afterglow)
//   digital  MCU decides coincidences with its own window and kicks a full glow
// Log columns: t_s, hv_V, on, A, B (hits in the interval), C (coincidences within win), D (delayed
// coincidences: B 1 ms after A or the reverse = an estimate of chance overlaps), v5_V (USB 5 V; v1 had the
// battery here), mode

#include <EEPROM.h>
#include <SPI.h>
#include <Wire.h>
#include <avr/sleep.h>

// Bump on every change that is flashed: MAJOR when the log or command format breaks old tools,
// MINOR for new commands or behavior, PATCH for fixes. Record it in CHANGELOG.md.
#define FW_VERSION "2.5.2"

// ---- pins (design/stardust_v2_pins.md) ----
// Tube A is the upper tube. Its wires go to the main board's net TUBE_B / PULSE_B pads (PA2): those pads are the
// nearer ones for the upper tube's wire, so the wires do not cross (2026-11-30). The schematic nets and the board
// silk get renamed to match before the production order; until then the prototype silk says "B" for tube A.
const uint8_t PIN_TUBE_A = PIN_PA2;   // pulse line through the divider: low while tube A conducts
const uint8_t PIN_TUBE_B = PIN_PA1;
const uint8_t PIN_BRIGHT = PIN_PA3;   // TCB1 WO -> 2N7002 + 47k across the 1M of the brightness divider
const uint8_t PIN_HV_DRV = PIN_PA4;   // TCD0 WOA -> SN74LVC1T45 -> 47R -> BSP125 gate
const uint8_t PIN_FADE = PIN_PA5;     // TCB0 WO -> 2N7002 + 220k across the glow capacitor
const uint8_t PIN_BTN = PIN_PA6;      // mode button to GND
const uint8_t PIN_HV_FB = PIN_PA7;    // HV / 364.6
const uint8_t PIN_FLASH_CS = PIN_PB7;
const uint8_t PIN_KICK = PIN_PB6;     // 2N7002 x2 pull PULSE_A and PULSE_B low together
const uint8_t PIN_V5 = PIN_PB5;       // V5 x 68k / 168k
const uint8_t PIN_DRAIN = PIN_PB4;    // 2N7002 + 470R empties the glow capacitor
const uint8_t PIN_KEEP = PIN_PB3;     // AO3400A + 50R keep-alive load
const uint8_t PIN_RTC_INT = PIN_PC4;
const uint8_t PIN_OUT = PIN_PC5;      // 2N7002 gate: HIGH pulls the OUT pad low

const uint8_t I2C_RTC = 0x51;         // PCF8563T
const uint8_t I2C_BARO = 0x77;        // TOKMAS BMP388 (not Bosch: registers like the Infineon DPS310)

// ---- high voltage ----
const float HV_DIV = (8 * 10.0e6 + 220e3) / 220e3;  // R20..R27 + R28 over R28
const float HV_MAX_SET = 450;     // highest target accepted (J321 plateau tops out around 440 V)
const float HV_TRIP = 470;        // above this the drive stops at once (the TVS clamps near 500 V)
const uint16_t HV_PERIOD = 256;   // 8 MHz / 256 = 31.25 kHz, above hearing (TCD0 on the system clock)
const uint16_t HV_ON_MAX = 120;   // 15 us on-time cap, in 125 ns counts
const uint32_t HV_STUCK_MS = 3000;
const float HV_RAMP = 0.5;        // V per ms: the pulse drive's set point rises this fast (soft start). From 0 V
                                  // straight to 450 V overshot past HV_TRIP about 20 V high (HK-003, 2026-12-16)  // on-time at the cap this long without reaching half the target -> fault

// ---- glow and output pulses ----
// The glow capacitor (2.2 uF) charges through the PNP stack and 47R (tau about 0.1 ms) while both pulse lines
// are low, so a KICK of a few hundred us fills it like a real coincidence does.
const uint16_t KICK_FULL_US = 400;    // one coincidence in digital mode, one hit in rad mode
const uint16_t DRAIN_US = 5000;       // 470R x 2.2uF = 1 ms, so 5 ms empties it
const uint16_t KICK_SETTLE_US = 100;  // pulse edges this long after KICK lets go are still ours, not a tube's
const uint16_t OUT_PULSE_US = 1000;
const uint32_t DELAY_US = 1000;       // offset for the delayed (chance) coincidence count
const uint32_t DT_MAX_US = 5000;      // widest pair reported by "dt on"
const uint32_t KEEP_QUIET_MS = 3000;  // no keep-alive pulse this long after the lamp was lit (5 V dips)
const uint32_t KEEP_WAIT_MAX_MS = 3000;  // ...but a due pulse waits at most this long: hits closer than
                                         // KEEP_QUIET_MS apart would otherwise hold it off for good

enum Mode : uint8_t { COSMIC, RAD, DIGITAL };
const char *const MODE_NAMES[] = {"cosmic", "rad", "digital"};

struct Settings {
  uint16_t magic;
  uint16_t hvTarget;  // V
  uint8_t mode;
  uint16_t winUs;
  uint16_t logS;
  uint8_t fill;       // cosmic: top the glow up on each coincidence (0 = the hardware alone). Was flashMs (60):
                      // saved boards read it as on
  uint16_t burstOn;   // HV pulse on-time in 125 ns counts, 0 = steady drive
  uint16_t deadUs;    // per-tube dead time for the MCU's count
  uint16_t bright;    // BRIGHT PWM duty x 256 (0-65280), 0 = brightest; the fraction is dithered (see serviceLook)
  uint16_t fade;      // FADE PWM duty x 256 (0-65280), 0 = longest afterglow
  uint8_t keepS;      // keep-alive interval, 0 = off
  uint16_t keepMs;    // keep-alive pulse length (up to the interval: then it stays on)
  uint8_t watch;      // tube watch on (1) / off (0)
  uint16_t dose;      // dose factor in 1e-5 uSv/h per CPM (660 = 0.0066, M4011: 1 uSv/h ~ 151 CPM)
};
const uint16_t MAGIC = 0x5E04;  // v2 layout: 16-bit keepMs (0x5E03 8-bit, 0x5E02 8-bit bright / fade, 0x5E01 no watch; v1 0x5D0x)
// Shipping values ("default"), chosen on HK-001 (2026-12-15). Day: brightest, the glow seen about 3.5 s in a lit room.
// A board that was never saved starts from these but with the HV off.
const Settings DEF = {MAGIC, 380, COSMIC, 100, 60, 1, 120, 200, 0, 4229, 5, 100, 1, 660};
Settings cfg = {MAGIC, 0, COSMIC, 100, 60, 1, 120, 200, 0, 4229, 5, 100, 1, 660};

// ---- brightness presets (the button steps through them; each may switch on by itself at a time of day) ----
// The Web page works out fade from the brightness so that the afterglow lasts the same number of seconds.
const uint8_t PRE_MAX = 5, PRE_NAME = 10;
struct Preset { uint16_t bright, fade, at; char name[PRE_NAME]; };   // at: minutes after midnight, 0xFFFF = never
const uint16_t PRE_NONE = 0xFFFF;
const Preset PRE_DEF[2] = {{0, 4229, 7 * 60, "\xE6\x98\xBC"},          // 昼, 7:00
                           {8000, 0, 23 * 60, "\xE5\xA4\x9C"}};       // 夜, 23:00: 0.8 mA, picked in the dark
// (while BRIGHT switches the glow dies about 2.2 times faster, so a dim preset needs the longest fade: about 3 s)
Preset pre[PRE_MAX];
uint8_t preN = 0, preCur = 0;
void usePreset(uint8_t i);
void preStamp();
extern uint32_t hvGoodSince;

// ---- event counting (interrupts) ----
volatile uint32_t lastA = 0, lastB = 0;
volatile uint16_t hitsA = 0, hitsB = 0, coinc = 0, delayed = 0;
volatile uint8_t pendingKickA = 0, pendingKickB = 0, pendingCoinc = 0;
volatile bool seenA = false, seenB = false;
volatile bool kickMask = false;  // KICK is pulling the pulse lines low: those edges are not tube hits

bool dtOn = false;
volatile int16_t dtBuf[16];
volatile uint8_t dtHead = 0, dtTail = 0;
static inline void pushDt(int16_t v) {
  uint8_t n = (dtHead + 1) & 15;
  if (n != dtTail) { dtBuf[dtHead] = v; dtHead = n; }
}

bool evOn = false;
volatile char evBuf[32];
volatile uint8_t evHead = 0, evTail = 0;
static inline void pushEv(char c) {
  if (!evOn) return;
  uint8_t n = (evHead + 1) & 31;
  if (n != evTail) { evBuf[evHead] = c; evHead = n; }
}

static inline bool within(uint32_t d, uint32_t lo, uint32_t hi) { return d >= lo && d <= hi; }

void onTubeA() {
  if (kickMask) return;
  uint32_t t = micros();
  if (seenA && t - lastA < cfg.deadUs) return;  // a repeat of the same discharge (lastA stays at the first)
  hitsA++;
  pendingKickA++;
  pushEv('A');
  if (seenB) {
    uint32_t d = t - lastB;  // B came first
    if (d <= cfg.winUs) { coinc++; pendingCoinc++; pushEv('C'); }
    if (within(d, DELAY_US - cfg.winUs, DELAY_US + cfg.winUs)) delayed++;
    if (dtOn && d <= DT_MAX_US) pushDt(-(int16_t)d);
  }
  lastA = t;
  seenA = true;
}

void onTubeB() {
  if (kickMask) return;
  uint32_t t = micros();
  if (seenB && t - lastB < cfg.deadUs) return;
  hitsB++;
  pendingKickB++;
  pushEv('B');
  if (seenA) {
    uint32_t d = t - lastA;
    if (d <= cfg.winUs) { coinc++; pendingCoinc++; pushEv('C'); }
    if (within(d, DELAY_US - cfg.winUs, DELAY_US + cfg.winUs)) delayed++;
    if (dtOn && d <= DT_MAX_US) pushDt((int16_t)d);
  }
  lastB = t;
  seenB = true;
}

// ---- BRIGHT / FADE PWM: TCB0 and TCB1 in 8-bit PWM, 8 MHz / 256 = 31 kHz ----
// Duty 0 and 255 are plain pin levels (TCB's PWM8 still gives a 1-clock spike at CCMPH = 0).
void pwmSetup(TCB_t &tcb, uint8_t pin) {
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
  tcb.CTRLA = 0;
  tcb.CTRLB = TCB_CNTMODE_PWM8_gc;
  tcb.CCMPL = 255;  // period (low byte first: it goes to TEMP, the high byte write commits both)
  tcb.CCMPH = 0;
  tcb.CNT = 0;
  tcb.CTRLA = TCB_CLKSEL_CLKDIV1_gc | TCB_ENABLE_bm;
}

void pwmSet(TCB_t &tcb, uint8_t pin, uint8_t d) {
  if (d == 0 || d == 255) {
    tcb.CTRLB &= ~TCB_CCMPEN_bm;
    digitalWrite(pin, d ? HIGH : LOW);
  } else {
    tcb.CCMPL = 255;
    tcb.CCMPH = d;
    tcb.CTRLB |= TCB_CCMPEN_bm;
  }
}

// The duties are 8-bit, but most of the visible range of both sits in the first few steps (the current and the
// afterglow go as 1 / duty), so they are set in 1/256 steps and dithered: every millisecond the PWM takes the duty
// or the next one up, so that the average is right. The glow capacitor (seconds) and the brightness divider's
// 10 nF behind 4.7 M (47 ms) smooth that out completely.
uint8_t lookB = 0, lookF = 0, accB = 0, accF = 0;
static inline uint8_t dither(uint16_t v, uint8_t &acc) {
  uint8_t hi = v >> 8;
  uint16_t a = (uint16_t)acc + (v & 0xFF);
  acc = a;                       // keeps the low byte
  return (a >> 8) && hi < 255 ? hi + 1 : hi;
}

// Once the glow has had 6 time constants to die away, FADE goes fully on (220 k / 47 k across the capacitor) until
// the next light: with fade near 0 the only path left is the 5.7 M divider, and the capacitor's leak (tens of nA)
// would hold a faint glow there for good (HK-001, 2026-12-14). litMs is defined with the glow outputs below.
extern uint32_t litMs;
// "0.0066" -> 660 for dec 5: a decimal number times 10^dec. atof / strtod would add about 900 bytes.
uint32_t parseFixed(const char *s, uint8_t dec) {
  uint32_t v = 0;
  int8_t d = -1;   // digits after the point so far, -1 before it
  for (; *s && d < (int8_t)dec; s++) {
    if (*s == '.') { if (d < 0) d = 0; continue; }
    if (*s < '0' || *s > '9') break;
    v = v * 10 + (*s - '0');
    if (d >= 0) d++;
  }
  for (d = max(d, (int8_t)0); d < (int8_t)dec; d++) v *= 10;
  return v;
}

uint32_t darkAfterFor(uint16_t fade) {
  float r = 1.0 / (1.0 / 5.7e6 + fade / 65280.0 / 47e3);
  return (uint32_t)(6 * 2.2e-6 * r * 1000);
}
uint32_t darkAfterMs() {
  static uint16_t f = 1;
  static uint32_t ms = 0;
  if (cfg.fade != f) { f = cfg.fade; ms = darkAfterFor(f); }   // only when fade changes (this runs every millisecond)
  return ms;
}

// "test <bright> <fade>": the look of a preset for one flash, without switching to it
uint16_t tryB, tryF;
uint32_t tryUntil = 0;

void serviceLook() {
  bool trying = tryUntil && (int32_t)(millis() - tryUntil) < 0;
  if (!trying) tryUntil = 0;
  uint8_t b = dither(trying ? tryB : cfg.bright, accB), f = dither(trying ? tryF : cfg.fade, accF);
  if (!trying && millis() - litMs > darkAfterMs()) f = 255;
  if (b != lookB) { lookB = b; pwmSet(TCB1, PIN_BRIGHT, b); }
  if (f != lookF) { lookF = f; pwmSet(TCB0, PIN_FADE, f); }
}

void applyLook() {   // a new look (button, clock, bright / fade) also ends a "test" preview
  tryUntil = 0;
  lookB = cfg.bright >> 8; lookF = cfg.fade >> 8;
  pwmSet(TCB1, PIN_BRIGHT, lookB);
  pwmSet(TCB0, PIN_FADE, lookF);
}

// ---- HV drive: TCD0 one-ramp, WOA high from 0 to CMPACLR, period CMPBCLR ----
// FAULTCTRL (which hands the pin to TCD0) and CTRLB are enable-protected: they only take while TCD0 is
// stopped, so they are written once in hvSetup(). Off = TCD0 stopped, and the pin then sits low.
// Steady drive: system clock (8 MHz, 125 ns). Pulse drive: system clock / 2 (4 MHz, 250 ns) so the period
// reaches 1 ms (v1: 5 MHz, 819 us).
const uint8_t TCD_STEADY = TCD_CLKSEL_SYSCLK_gc | TCD_SYNCPRES_DIV1_gc | TCD_CNTPRES_DIV1_gc;
const uint8_t TCD_PULSE = TCD_CLKSEL_SYSCLK_gc | TCD_SYNCPRES_DIV2_gc | TCD_CNTPRES_DIV1_gc;
float onCounts = 0;
uint32_t allMs = 0, runSince = 0;  // pulse drive bookkeeping
float runEq = 0;                   // pulses sent, in ms at the steady 31 kHz rate
uint32_t stuckSince = 0;
const char *fault = nullptr;
uint8_t faultCode = 0;      // blink code of the fault that stopped the HV: 1 A silent, 2 B silent, 3 both,
                            // 4 HV, 5 continuous discharge (one long blink); 0 = none
uint16_t resumeTarget = 0;  // the HV target before a fault stopped it
volatile bool tcdRunning = false;
// The drive's own watchdog: the timer keeps pulsing at the last on-time until hvBurst() / hvControl() runs again,
// so anything that blocks the loop (a long reply waiting for room in the serial buffer, about 10 ms for "status")
// left it at full drive. Starting from 0 V to 450 V with "status" sent every 0.3 s overshot past HV_TRIP in 2 of
// 3 tries (HK-003, 2026-12-16). The RTC's PIT (1024 Hz, unused otherwise) stops the timer when regulation has not
// run for 3 ticks (8 in steady drive, which regulates every 5 ms); the next regulation step starts it again.
volatile uint8_t driveAge = 0;
ISR(RTC_PIT_vect) {
  RTC.PITINTFLAGS = RTC_PI_bm;
  if (tcdRunning && ++driveAge > (cfg.burstOn ? 3 : 8)) { TCD0.CTRLA = TCD_STEADY; tcdRunning = false; }
}
const uint16_t PULSE_FAST = HV_PERIOD / 2;  // period in 250 ns counts at the steady 31 kHz rate
const uint16_t PULSE_SLOW = 4095;           // the longest TCD0 period: 1.02 ms, 980 Hz
const float PULSE_DUTY = 0.7;               // share of 1 ms steps the drive should be on
const float PULSE_DUTY_K = 1.0 / 64;        // the share is averaged over about 64 ms
const float PULSE_RATE_K = 0.002;           // period change per ms per unit of share error (seconds to settle)
float pulsePeriod = PULSE_FAST;
float pulseDuty = PULSE_DUTY;

void hvSetup() {
  digitalWrite(PIN_HV_DRV, LOW);
  pinMode(PIN_HV_DRV, OUTPUT);
  TCD0.CTRLA = 0;  // stop (the core may have started it for PWM)
  TCD0.CTRLB = TCD_WGMODE_ONERAMP_gc;
  TCD0.CMPASET = 0;
  TCD0.CMPACLR = 0;
  TCD0.CMPBSET = 0;
  TCD0.CMPBCLR = HV_PERIOD - 1;
  _PROTECTED_WRITE(TCD0.FAULTCTRL, TCD_CMPAEN_bm);  // WOA drives PA4; its value is low while TCD0 is stopped
  tcdRunning = false;
  RTC.CLKSEL = RTC_CLKSEL_INT32K_gc;
  while (RTC.PITSTATUS) {}
  RTC.PITINTCTRL = RTC_PI_bm;
  RTC.PITCTRLA = RTC_PERIOD_CYC32_gc | RTC_PITEN_bm;   // 32768 / 32 = 1024 Hz
}

void hvApply(uint16_t counts) {
  if (counts == 0) {
    if (tcdRunning) {
      TCD0.CTRLA = TCD_STEADY;  // stop
      tcdRunning = false;
    }
    return;
  }
  TCD0.CMPACLR = counts;
  if (!tcdRunning) {
    TCD0.CMPBCLR = HV_PERIOD - 1;  // the pulse drive may have left a longer period
    while (!(TCD0.STATUS & TCD_ENRDY_bm)) {}
    TCD0.CTRLA = TCD_STEADY | TCD_ENABLE_bm;
    tcdRunning = true;
  } else {
    TCD0.CTRLE = TCD_SYNCEOC_bm;  // take the new value at the end of this cycle
  }
}

void histAdd(uint8_t code);

void hvStop(const char *why) {
  onCounts = 0;
  runSince = 0;
  pulsePeriod = PULSE_FAST;
  pulseDuty = PULSE_DUTY;
  hvApply(0);
  if (why) {
    fault = why;
    if (!faultCode) { faultCode = 4; histAdd(4); }  // HV fault; the watch sets its own code (and history) first
    if (cfg.hvTarget) resumeTarget = cfg.hvTarget;
    cfg.hvTarget = 0;
    Serial.print(F("! HV stopped: "));
    Serial.println(why);
  }
}

float readHV() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 8; i++) sum += analogRead(PIN_HV_FB);
  return sum / 8.0 / 1023.0 * 1.5 * HV_DIV;
}

float readV5() {
  analogReference(INTERNAL2V5);
  analogRead(PIN_V5);  // let the reference settle
  float v = analogRead(PIN_V5) / 1023.0 * 2.5 * (100e3 + 68e3) / 68e3;
  analogReference(INTERNAL1V5);
  analogRead(PIN_HV_FB);
  return v;
}

float hvNow = 0;

// Pulse drive for hvon > 0 (see the v1 CHANGELOG 1.6.0): the on/off decision is made every 1 ms, and while on,
// the pulses come at a rate tuned slowly so that the drive is on in about PULSE_DUTY of the steps. Each
// on-step then sends only a few pulses, so the HV ripple is small and far above what the eye follows.
void hvPulse(uint16_t counts) {  // counts in 125 ns, like hvon
  TCD0.CMPACLR = (counts + 1) / 2;
  TCD0.CMPBCLR = (uint16_t)pulsePeriod - 1;
  if (!tcdRunning) {
    while (!(TCD0.STATUS & TCD_ENRDY_bm)) {}
    TCD0.CTRLA = TCD_PULSE | TCD_ENABLE_bm;
    tcdRunning = true;
  } else {
    TCD0.CTRLE = TCD_SYNCEOC_bm;
  }
}

void hvBurst() {
  driveAge = 0;
  uint16_t raw = analogRead(PIN_HV_FB) + analogRead(PIN_HV_FB);
  float v = raw / 2.0 / 1023.0 * 1.5 * HV_DIV;
  hvNow += (v - hvNow) * 0.1;  // smoothed for the log and status
  if (v > HV_TRIP) { if (tcdRunning || cfg.hvTarget) hvStop("over voltage"); return; }  // report once
  allMs++;
  static float ramp = 0;
  if (cfg.hvTarget == 0) { if (tcdRunning) hvStop(nullptr); runSince = 0; pulsePeriod = PULSE_FAST; ramp = 0; return; }
  if (ramp == 0) ramp = v;      // start from where the HV is (it may still hold charge)
  ramp = min((float)cfg.hvTarget, ramp + HV_RAMP);
  bool on = v < ramp;
  pulseDuty += ((on ? 1.0 : 0.0) - pulseDuty) * PULSE_DUTY_K;
  pulsePeriod *= 1 - PULSE_RATE_K * (pulseDuty - PULSE_DUTY);  // on too often: pulse faster
  pulsePeriod = constrain(pulsePeriod, PULSE_FAST, PULSE_SLOW);
  if (on) {
    hvPulse(min(cfg.burstOn, HV_ON_MAX));
    runEq += PULSE_FAST / pulsePeriod;
    if (!runSince) runSince = millis();
    if (v < cfg.hvTarget * 0.5 && millis() - runSince > HV_STUCK_MS) hvStop("no rise at full drive (feedback open or short?)");
  } else {
    hvApply(0);
    runSince = 0;
  }
}

// Integral control on the on-time, every 5 ms (steady drive, hvon 0).
void hvControl() {
  driveAge = 0;
  hvNow = readHV();
  if (hvNow > HV_TRIP) { hvStop("over voltage"); return; }
  if (cfg.hvTarget == 0) { if (onCounts) hvStop(nullptr); return; }
  float err = cfg.hvTarget - hvNow;
  onCounts += constrain(err * 0.004, -0.8, 0.4);  // v1's steps scaled to 125 ns counts
  onCounts = constrain(onCounts, 0, HV_ON_MAX);
  hvApply((uint16_t)onCounts);
  if (onCounts >= HV_ON_MAX && hvNow < cfg.hvTarget * 0.5) {
    if (!stuckSince) stuckSince = millis();
    if (millis() - stuckSince > HV_STUCK_MS) hvStop("no rise at full drive (feedback open or short?)");
  } else {
    stuckSince = 0;
  }
}

// ---- glow kick, drain and OUT pulses, timed from loop() so the interrupts never wait ----
// kick: KICK high for us microseconds (both pulse lines low = the PNP stack charges the glow capacitor), then
// after holdUs from the start (0 = never) DRAIN empties it, so the lamp goes dark at once.
uint32_t kickUntil = 0, maskUntil = 0, drainAt = 0, drainUntil = 0, outUntil = 0, litMs = 0;
bool kickOn = false, maskOn = false, drainPending = false, drainOn = false, outOn = false;

void kick(uint32_t us, uint32_t holdUs = 0) {
  uint32_t now = micros();
  if (drainOn) { digitalWriteFast(PIN_DRAIN, LOW); drainOn = false; }  // a new hit wins over an old flash ending
  kickMask = true;
  digitalWriteFast(PIN_KICK, HIGH);
  uint32_t until = now + us;
  if (!kickOn || (int32_t)(until - kickUntil) > 0) kickUntil = until;
  kickOn = true;
  maskOn = false;
  drainPending = holdUs > 0;
  drainAt = now + holdUs;
  litMs = millis();
}

void drainNow() {
  digitalWriteFast(PIN_DRAIN, HIGH);
  drainUntil = micros() + DRAIN_US;
  drainOn = true;
}

void outPulse() {
  digitalWriteFast(PIN_OUT, HIGH);
  outUntil = micros() + OUT_PULSE_US;
  outOn = true;
}

void serviceOutputs() {
  uint32_t now = micros();
  if (kickOn && (int32_t)(now - kickUntil) >= 0) {
    kickOn = false;
    digitalWriteFast(PIN_KICK, LOW);
    maskUntil = now + KICK_SETTLE_US;  // the pulse lines rise again: keep ignoring their edges a moment
    maskOn = true;
  }
  if (maskOn && (int32_t)(now - maskUntil) >= 0) {
    maskOn = false;
    kickMask = false;
  }
  if (drainPending && !kickOn && (int32_t)(now - drainAt) >= 0) {
    drainPending = false;
    drainNow();
  }
  if (drainOn && (int32_t)(now - drainUntil) >= 0) {
    digitalWriteFast(PIN_DRAIN, LOW);
    drainOn = false;
  }
  if (outOn && (int32_t)(now - outUntil) >= 0) {
    digitalWriteFast(PIN_OUT, LOW);
    outOn = false;
  }
}

void handleEvents() {
  noInterrupts();
  uint8_t a = pendingKickA, b = pendingKickB, c = pendingCoinc;
  pendingKickA = pendingKickB = pendingCoinc = 0;
  interrupts();
  if (c) litMs = millis();  // the hardware lit the lamp (all modes)
  if (cfg.mode == RAD) {
    if (a + b) {
      kick(KICK_FULL_US);
      outPulse();
    }
  } else if (c) {
    // Top the glow up ("fill on", the default): the hardware only charges C40 while the two pulses overlap, and the
    // PNP stack (10 k base drive, about 50 mA) needs about 0.2 ms to fill 2.2 uF, so a hit often gets 40 % or less.
    // Bright presets hid it; a dim one (night, 0.8 mA) then barely showed (HK-001, 2026-12-15). With the kick a hit
    // looks exactly like "test". "fill off" leaves the light to the hardware alone (dimmer, uneven).
    if (cfg.fill || cfg.mode == DIGITAL) kick(KICK_FULL_US);
    outPulse();
  }
}

// ---- keep-alive for power banks that switch off at low current ----
uint32_t keepUntil = 0, keepLast = 0, keepGapMax = 0;  // keepGapMax: longest time between pulse starts (ms)
bool keepOn = false;

void serviceKeep() {
  uint32_t now = millis();
  if (keepOn && (int32_t)(now - keepUntil) >= 0) { digitalWriteFast(PIN_KEEP, LOW); keepOn = false; }
  if (!cfg.keepS || keepOn) return;
  uint32_t gap = now - keepLast;
  if (gap < (uint32_t)cfg.keepS * 1000) return;
  if (kickOn || drainOn) return;  // a few ms at most
  bool late = gap >= (uint32_t)cfg.keepS * 1000 + KEEP_WAIT_MAX_MS;
  if (now - litMs < KEEP_QUIET_MS && !late) return;  // the 5 V dip would show in the glow
  if (keepLast && gap > keepGapMax) keepGapMax = gap;
  keepLast = now;
  digitalWriteFast(PIN_KEEP, HIGH);
  keepUntil = now + cfg.keepMs;
  keepOn = true;
}

// ---- mode button ----
uint8_t btnHist = 0xFF;
// Blocking wait that keeps the HV regulated: in pulse drive the timer runs at full on-time until hvBurst()
// stops it, so the drive must never be left alone for more than a few ms.
void waitMs(uint16_t ms) {
  uint32_t t0 = millis(), last = t0;
  while (millis() - t0 < ms) {
    if (millis() != last) {
      last = millis();
      if (cfg.burstOn) hvBurst();
    }
    __asm__ __volatile__("wdr");
  }
}

// Shows the mode as 1-3 short flashes: KICK fills the glow capacitor, DRAIN empties it at once, so the flashes
// stay apart however long FADE makes the glow.
void blinkMode() {
  kickMask = true;
  for (uint8_t i = 0; i <= cfg.mode; i++) {
    digitalWriteFast(PIN_KICK, HIGH);
    waitMs(150);
    digitalWriteFast(PIN_KICK, LOW);
    digitalWriteFast(PIN_DRAIN, HIGH);
    waitMs(300);
    digitalWriteFast(PIN_DRAIN, LOW);
  }
  kickOn = drainOn = drainPending = maskOn = false;
  kickMask = false;
}

void resumeHV();

const uint16_t BTN_LONG_MS = 1000;

void serviceButton() {
  static uint32_t last = 0, downAt = 0;
  static bool down = false, longDone = false;
  if (millis() - last < 10) return;
  last = millis();
  btnHist = (btnHist << 1) | digitalRead(PIN_BTN);
  if (!down && btnHist == 0xF0) {   // high for 40 ms, then low for 40 ms: pressed
    down = true; longDone = false; downAt = millis();
  }
  if (!down) return;
  if (!longDone && millis() - downAt >= BTN_LONG_MS && !faultCode) {   // held: switch the mode at once
    longDone = true;
    cfg.mode = cfg.mode == RAD ? COSMIC : RAD;   // digital is an experiment: set it from the Web page or by command
    Settings saved;
    EEPROM.get(0, saved);
    if (saved.magic == MAGIC) EEPROM.put(offsetof(Settings, mode), cfg.mode);  // keep the mode across power-offs
    Serial.print(F("mode "));
    Serial.println(MODE_NAMES[cfg.mode]);
    blinkMode();
  }
  if (btnHist == 0x0F) {            // low for 40 ms, then high for 40 ms: released
    down = false;
    if (faultCode) { resumeHV(); return; }
    if (longDone) return;
    usePreset((preCur + 1) % preN);
    preStamp();
    Serial.print(F("# pre ")); Serial.println(preCur);
    kick(KICK_FULL_US);             // one flash at the new brightness
  }
}

// ---- board check: RTC, barometer, flash ----
bool i2cRead(uint8_t addr, uint8_t reg, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

bool i2cWrite(uint8_t addr, uint8_t reg, uint8_t v) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(v);
  return Wire.endTransmission() == 0;
}

void printHex(uint8_t v) {
  if (v < 16) Serial.print('0');
  Serial.print(v, HEX);
}

// A battery-backed RTC cut off in the middle of a read can hold SDA low for good (2026-12-13, PROTO-2: both chips
// "no answer" until the coin cell came out). Clock SCL until SDA is let go, then a STOP, then start TWI again.
void i2cRecover() {
  Wire.end();
  pinMode(PIN_PB1, INPUT_PULLUP);    // SDA
  for (uint8_t i = 0; i < 9 && !digitalRead(PIN_PB1); i++) {
    pinMode(PIN_PB0, OUTPUT); digitalWriteFast(PIN_PB0, LOW); delayMicroseconds(5);
    pinMode(PIN_PB0, INPUT_PULLUP); delayMicroseconds(5);
  }
  pinMode(PIN_PB1, OUTPUT); digitalWriteFast(PIN_PB1, LOW); delayMicroseconds(5);   // STOP: SDA rises while SCL is high
  pinMode(PIN_PB0, INPUT_PULLUP); delayMicroseconds(5);
  pinMode(PIN_PB1, INPUT_PULLUP); delayMicroseconds(5);
  Wire.begin();
  Wire.setClock(100000);
}

void rtcSetup() {
  i2cWrite(I2C_RTC, 0x0D, 0x00);  // CLKOUT off (not wired; saves current)
}

void probe() {
  uint8_t b[7];
  Serial.print(F("# rtc 0x51: "));
  if (i2cRead(I2C_RTC, 0x02, b, 7)) {
    // seconds .. years in BCD; bit 7 of seconds (VL) = the clock lost power since it was last set
    Serial.print(F("ok, 20"));
    printHex(b[6]); Serial.print('-'); printHex(b[5] & 0x1F); Serial.print('-'); printHex(b[3] & 0x3F);
    Serial.print(' ');
    printHex(b[2] & 0x3F); Serial.print(':'); printHex(b[1] & 0x7F); Serial.print(':'); printHex(b[0] & 0x7F);
    Serial.println(b[0] & 0x80 ? F(" (not set / lost power)") : F(""));
  } else {
    Serial.println(F("no answer"));
  }
  Serial.print(F("# baro 0x77: "));
  if (i2cRead(I2C_BARO, 0x0D, b, 1)) {  // product / revision id
    Serial.print(F("ok, id 0x"));
    printHex(b[0]);
    Serial.println(b[0] == 0x11 ? F(" (as the datasheet)") : F(" (unexpected)"));
  } else {
    Serial.println(F("no answer"));
  }
  Serial.print(F("# flash: "));
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWriteFast(PIN_FLASH_CS, LOW);
  SPI.transfer(0xAB);  // release from power-down
  digitalWriteFast(PIN_FLASH_CS, HIGH);
  delayMicroseconds(50);
  digitalWriteFast(PIN_FLASH_CS, LOW);
  SPI.transfer(0x9F);  // JEDEC id
  uint8_t m = SPI.transfer(0), t = SPI.transfer(0), c = SPI.transfer(0);
  digitalWriteFast(PIN_FLASH_CS, HIGH);
  SPI.endTransaction();
  printHex(m); Serial.print(' '); printHex(t); Serial.print(' '); printHex(c);
  Serial.println(m == 0xEF && t == 0x40 && c == 0x18 ? F(" (W25Q128JV, 16 MB)") : F(" (unexpected)"));
  Serial.print(F("# v5 ")); Serial.print(readV5(), 2);
  Serial.print(F(" V, rtc int ")); Serial.print(digitalRead(PIN_RTC_INT) ? F("high") : F("low"));
  Serial.print(F(", button ")); Serial.println(digitalRead(PIN_BTN) ? F("up") : F("down"));
}

// ---- barometer: TOKMAS BMP388 (datasheet: DPS310-like registers plus c31 / c40, like Goertek SPL07-003) ----
// Pressure 16x oversampling (27.6 ms, 0.5 Pa RMS; needs P_SHIFT), temperature 1x (internal sensor), both in
// background mode at 1 per second. Pcomp = c00 + P(c10 + P(c20 + P(c30 + P c40))) + T(c01 + P(c11 + P(c21 + P c31)))
// with P = Praw / kP, T = Traw / kT; Tcomp = c0 / 2 + c1 T.
const float BARO_KP = 253952.0;   // 16 times
const float BARO_KT = 524288.0;   // single
struct { int16_t c0, c1, c01, c11, c20, c21, c30, c31, c40; int32_t c00, c10; } bc;
bool baroOk = false;

static inline int32_t sext(int32_t v, uint8_t bits) { return (v ^ (1L << (bits - 1))) - (1L << (bits - 1)); }

bool baroSetup() {
  uint8_t b[21];
  uint32_t t0 = millis();
  do {  // coefficients and the sensor's own start-up must be done
    if (!i2cRead(I2C_BARO, 0x08, b, 1)) return baroOk = false;
    if ((b[0] & 0xC0) == 0xC0) break;
    delay(5);
  } while (millis() - t0 < 200);
  if (!i2cRead(I2C_BARO, 0x10, b, 21)) return baroOk = false;
  bc.c0 = sext(((int32_t)b[0] << 4) | (b[1] >> 4), 12);
  bc.c1 = sext(((int32_t)(b[1] & 0x0F) << 8) | b[2], 12);
  bc.c00 = sext(((int32_t)b[3] << 12) | ((int32_t)b[4] << 4) | (b[5] >> 4), 20);
  bc.c10 = sext(((int32_t)(b[5] & 0x0F) << 16) | ((int32_t)b[6] << 8) | b[7], 20);
  bc.c01 = (int16_t)((b[8] << 8) | b[9]);
  bc.c11 = (int16_t)((b[10] << 8) | b[11]);
  bc.c20 = (int16_t)((b[12] << 8) | b[13]);
  bc.c21 = (int16_t)((b[14] << 8) | b[15]);
  bc.c30 = (int16_t)((b[16] << 8) | b[17]);
  bc.c31 = sext(((int32_t)b[18] << 4) | (b[19] >> 4), 12);
  bc.c40 = sext(((int32_t)(b[19] & 0x0F) << 8) | b[20], 12);
  baroOk = i2cWrite(I2C_BARO, 0x06, 0x04)     // PRS_CFG: 1 per second, 16 times
        && i2cWrite(I2C_BARO, 0x07, 0x00)     // TMP_CFG: 1 per second, single
        && i2cWrite(I2C_BARO, 0x09, 0x04)     // CFG_REG: P_SHIFT (needed above 8 times)
        && i2cWrite(I2C_BARO, 0x08, 0x07);    // MEAS_CFG: background pressure and temperature, internal T
  return baroOk;
}

// hPa and deg C from the latest background results; false if the sensor did not answer
bool baroRead(float &hpa, float &degC) {
  uint8_t b[6];
  if (!baroOk && !baroSetup()) return false;
  if (!i2cRead(I2C_BARO, 0x00, b, 6)) return false;
  float p = sext(((int32_t)b[0] << 16) | ((int32_t)b[1] << 8) | b[2], 24) / BARO_KP;
  float t = sext(((int32_t)b[3] << 16) | ((int32_t)b[4] << 8) | b[5], 24) / BARO_KT;
  degC = bc.c0 * 0.5 + bc.c1 * t;
  float pa = bc.c00 + p * (bc.c10 + p * (bc.c20 + p * (bc.c30 + p * bc.c40)))
           + t * (bc.c01 + p * (bc.c11 + p * (bc.c21 + p * bc.c31)));
  hpa = pa / 100.0;
  return true;
}

void printBaro(bool coef) {
  float hpa, degC;
  if (!baroRead(hpa, degC)) { Serial.println(F("# baro: no answer")); return; }
  Serial.print(F("# baro ")); Serial.print(hpa, 2); Serial.print(F(" hPa, ")); Serial.print(degC, 2);
  Serial.println(F(" C"));
  if (coef) {
    Serial.print(F("# coef c0 ")); Serial.print(bc.c0); Serial.print(F(" c1 ")); Serial.print(bc.c1);
    Serial.print(F(" c00 ")); Serial.print(bc.c00); Serial.print(F(" c10 ")); Serial.print(bc.c10);
    Serial.print(F(" c01 ")); Serial.print(bc.c01); Serial.print(F(" c11 ")); Serial.print(bc.c11);
    Serial.print(F(" c20 ")); Serial.print(bc.c20); Serial.print(F(" c21 ")); Serial.print(bc.c21);
    Serial.print(F(" c30 ")); Serial.print(bc.c30); Serial.print(F(" c31 ")); Serial.print(bc.c31);
    Serial.print(F(" c40 ")); Serial.println(bc.c40);
  }
}

// HV regulation, glow outputs and the watchdog: everything that must keep running while something else blocks
// (flash erase, long dumps). In pulse drive the timer runs at full on-time until hvBurst() stops it, so the drive
// must never be left alone for more than a few ms.
void serviceCore() {
  static uint32_t lastCtl = 0;
  static uint8_t ctlN = 0;
  if (millis() != lastCtl) {
    lastCtl = millis();
    if (cfg.burstOn) hvBurst();
    else if (++ctlN >= 5) { ctlN = 0; hvControl(); }
    serviceLook();
  }
  handleEvents();
  serviceOutputs();
  __asm__ __volatile__("wdr");  // a hang resets the chip; the HV gate, KICK and DRAIN are pulled low in reset
}

// ---- flash write test and RTC setting (bring-up) ----
static inline uint8_t bcd(uint8_t v) { return (v / 10) << 4 | (v % 10); }
static inline uint8_t unbcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }

void flashCmd(uint8_t c) {
  digitalWriteFast(PIN_FLASH_CS, LOW);
  SPI.transfer(c);
  digitalWriteFast(PIN_FLASH_CS, HIGH);
}

void flashAddr(uint8_t c, uint32_t a) {
  SPI.transfer(c);
  SPI.transfer(a >> 16); SPI.transfer(a >> 8); SPI.transfer(a);
}

bool flashWait(uint16_t ms) {  // until the busy bit clears
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    digitalWriteFast(PIN_FLASH_CS, LOW);
    SPI.transfer(0x05);
    uint8_t st = SPI.transfer(0);
    digitalWriteFast(PIN_FLASH_CS, HIGH);
    if (!(st & 1)) return true;
    serviceCore();
  }
  return false;
}

// rtc YYYY-MM-DD HH:MM:SS sets the clock (and clears the lost-power flag); rtc alone prints it via probe
void rtcSet(char *date, char *time) {
  // YYYY-MM-DD HH:MM:SS by position (sscanf would cost about 1.5 KB of program space)
  if (strlen(date) != 10 || strlen(time) != 8) {
    Serial.println(F("# rtc: use rtc YYYY-MM-DD HH:MM:SS"));
    return;
  }
  int y = atoi(date), mo = atoi(date + 5), d = atoi(date + 8);
  int h = atoi(time), mi = atoi(time + 3), s = atoi(time + 6);
  Wire.beginTransmission(I2C_RTC);
  Wire.write(0x02);
  Wire.write(bcd(s)); Wire.write(bcd(mi)); Wire.write(bcd(h));
  Wire.write(bcd(d)); Wire.write(0); Wire.write(bcd(mo)); Wire.write(bcd(y % 100));
  Serial.println(Wire.endTransmission() == 0 ? F("# rtc set") : F("# rtc: no answer"));
}

// ---- record log in the flash: one 32-byte record per minute, a ring over all but the last (test) sector ----
// 16 MB - 4 KB = 524,160 records = 364 days at one a minute; the oldest are overwritten after that.
// Each new 4 KB sector is erased when the first record goes into it. At start-up the record with the highest
// sequence number is found (first record of every sector, then within that sector) and writing goes on after it.
// Time is the RTC's local time (JST as set from the Mac), as seconds since 2000-01-01 00:00.
// Layout (little-endian): 0 marker 0x5D, 1 layout 1, 2 seq u32, 6 time u32, 10 seconds counted u16,
// 12 A u16, 14 B u16, 16 C u16, 18 D u16, 20 pressure in 0.1 Pa i32, 24 temperature in 0.01 C i16,
// 26 HV in 0.1 V u16, 28 USB 5 V in mV u16, 30 mode u8, 31 flags u8 (1 = RTC lost power, 2 = HV fault,
// 4 = no barometer)
const uint32_t REC_END = 0xFFF000;
const uint16_t REC_SIZE = 32;
const uint16_t REC_S = 60;
const uint8_t REC_MARK = 0x5D;
uint32_t recWp = 0, recSeq = 0;
struct Acc { uint16_t a, b, c, d; };
Acc logAcc = {0, 0, 0, 0}, recAcc = {0, 0, 0, 0}, secAcc = {0, 0, 0, 0};

int32_t daysFromCivil(int16_t y, uint8_t m, uint8_t d) {  // days since 1970-01-01 (H. Hinnant)
  y -= m <= 2;
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  uint16_t yoe = y - era * 400;
  uint16_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  uint32_t doe = (uint32_t)yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097L + (int32_t)doe - 719468L;
}

void civilFromDays(int32_t z, int16_t &y, uint8_t &m, uint8_t &d) {
  z += 719468L;
  int32_t era = (z >= 0 ? z : z - 146096L) / 146097L;
  uint32_t doe = z - era * 146097L;
  uint16_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  uint16_t doy = doe - (365UL * yoe + yoe / 4 - yoe / 100);
  uint16_t mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y = yoe + era * 400 + (m <= 2);
}

const int32_t DAYS_2000 = 10957;  // 1970-01-01 to 2000-01-01

// seconds since 2000-01-01 from the RTC; lost = the clock stopped since it was set
bool rtcNow(uint32_t &t, bool &lost) {
  uint8_t b[7];
  if (!i2cRead(I2C_RTC, 0x02, b, 7)) return false;
  lost = b[0] & 0x80;
  int32_t days = daysFromCivil(2000 + unbcd(b[6]), unbcd(b[5] & 0x1F), unbcd(b[3] & 0x3F)) - DAYS_2000;
  t = days * 86400UL + unbcd(b[2] & 0x3F) * 3600UL + unbcd(b[1] & 0x7F) * 60UL + unbcd(b[0] & 0x7F);
  return true;
}

void print2(char sep, uint8_t v) {
  Serial.print(sep);
  if (v < 10) Serial.print('0');
  Serial.print(v);
}

void printTime(uint32_t t) {
  int16_t y; uint8_t m, d;
  civilFromDays(t / 86400UL + DAYS_2000, y, m, d);
  uint32_t s = t % 86400UL;
  Serial.print(y); print2('-', m); print2('-', d); print2(' ', s / 3600); print2(':', s / 60 % 60); print2(':', s % 60);
}

// ---- brightness presets ----
const uint8_t EE_PRE_CUR = 80, EE_PRE = 176;  // EEPROM: the preset in use, then PRE_MAX x 16 bytes up to 255

void usePreset(uint8_t i) {
  if (i >= preN) return;
  preCur = i;
  cfg.bright = pre[i].bright;
  cfg.fade = pre[i].fade;
  applyLook();
  EEPROM.update(EE_PRE_CUR, i);   // the button and the clock change it: kept across power-offs without "save"
}

void preDefaults() {
  memset(pre, 0, sizeof(pre));
  memcpy(pre, PRE_DEF, sizeof(PRE_DEF));
  preN = sizeof(PRE_DEF) / sizeof(Preset);
}

void preLoad() {
  preN = 0;
  for (uint8_t i = 0; i < PRE_MAX; i++) {
    EEPROM.get(EE_PRE + i * sizeof(Preset), pre[preN]);
    if (pre[preN].bright != 0xFFFF) preN++;
  }
  if (!preN) preDefaults();
  uint8_t c = EEPROM.read(EE_PRE_CUR);
  usePreset(c < preN ? c : 0);
}

void preSave() {
  Preset none;
  memset(&none, 0xFF, sizeof(none));
  for (uint8_t i = 0; i < PRE_MAX; i++) EEPROM.put(EE_PRE + i * sizeof(Preset), i < preN ? pre[i] : none);
}

void preList() {
  for (uint8_t i = 0; i < preN; i++) {
    Serial.print(F("pre,")); Serial.print(i); Serial.print(',');
    Serial.print(pre[i].bright); Serial.print(','); Serial.print(pre[i].fade); Serial.print(',');
    Serial.print(pre[i].at == PRE_NONE ? -1 : (int16_t)pre[i].at); Serial.print(',');
    for (uint8_t k = 0; k < PRE_NAME && pre[i].name[k]; k++) Serial.print(pre[i].name[k]);
    Serial.println();
  }
  Serial.print(F("# pre ")); Serial.print(preCur); Serial.print('/'); Serial.println(preN);
}

void preCommand(char *a1) {
  if (!a1) { preList(); return; }
  if (!strcmp(a1, "del")) {
    char *a2 = strtok(nullptr, " ");
    uint8_t i = a2 ? atoi(a2) : 255;
    if (i < preN && preN > 1) {
      for (uint8_t k = i; k + 1 < preN; k++) pre[k] = pre[k + 1];
      preN--;
      usePreset(preCur > i ? preCur - 1 : min(preCur, (uint8_t)(preN - 1)));
      preSave();
    }
    preList();
    return;
  }
  uint8_t i = atoi(a1);
  char *b = strtok(nullptr, " "), *f = strtok(nullptr, " "), *at = strtok(nullptr, " "), *nm = strtok(nullptr, "");
  if (!b) { usePreset(i); preStamp(); preList(); return; }
  if (!f || !at || !nm || i > preN || i >= PRE_MAX) { Serial.println(F("# pre <i> <bright> <fade> <at> <name>")); return; }
  Preset &p = pre[i];
  p.bright = constrain(atol(b), 0, 65280);
  p.fade = constrain(atol(f), 0, 65280);
  int16_t m = atoi(at);
  p.at = m < 0 || m >= 1440 ? PRE_NONE : m;
  memset(p.name, 0, PRE_NAME);
  strncpy(p.name, nm, PRE_NAME);   // cut at PRE_NAME bytes (the Web page keeps UTF-8 whole characters)
  if (i == preN) preN++;
  if (i == preCur) usePreset(i);
  preSave();   // presets are kept at once, without "save" (only the bytes that changed are written)
  preList();
}

// The clock switches presets: the one whose time came last (yesterday's last one before today's first). Checked
// every minute; switching happens when that answer changes, so a button press holds until the next set time.
// At start-up the scheduled one is taken, unless a preset was picked by hand (button or "pre <i>") after its time:
// that choice holds across power-offs until the next set time (a set time passed while off still switches).
uint8_t schedLast = 255;
const uint8_t EE_PRE_AT = 89;    // EEPROM 89-92: when a preset was last picked by hand (RTC seconds)
void preStamp() {
  uint32_t t;
  bool lost;
  if (rtcNow(t, lost) && !lost) EEPROM.put(EE_PRE_AT, t);
}
void preSchedule() {
  uint32_t t;
  bool lost;
  if (!rtcNow(t, lost) || lost) return;
  uint16_t m = t % 86400UL / 60;
  uint8_t best = 255, last = 255;
  for (uint8_t i = 0; i < preN; i++) {
    if (pre[i].at == PRE_NONE) continue;
    if (pre[i].at <= m && (best == 255 || pre[i].at > pre[best].at)) best = i;
    if (last == 255 || pre[i].at > pre[last].at) last = i;
  }
  if (best == 255) best = last;
  if (best == 255 || best == schedLast) return;
  if (schedLast == 255) {         // start-up
    uint32_t hand, at = t - t % 86400UL + pre[best].at * 60UL;   // when the scheduled one came
    if (at > t) at -= 86400UL;    // yesterday's
    EEPROM.get(EE_PRE_AT, hand);
    schedLast = best;
    if (hand >= at && hand <= t) return;   // picked by hand since then: keep it
  }
  schedLast = best;
  if (best != preCur) { usePreset(best); Serial.print(F("# pre ")); Serial.print(preCur); Serial.println(F(" (clock)")); }
}

const SPISettings FLASH_SPI(4000000, MSBFIRST, SPI_MODE0);  // built once (each SPISettings(...) costs code)

void flashRead(uint32_t a, uint8_t *buf, uint16_t n) {
  digitalWriteFast(PIN_FLASH_CS, LOW);
  flashAddr(0x03, a);
  for (uint16_t i = 0; i < n; i++) buf[i] = SPI.transfer(0);
  digitalWriteFast(PIN_FLASH_CS, HIGH);
}

static inline uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint16_t rd16(const uint8_t *p) { return p[0] | (uint16_t)p[1] << 8; }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

uint32_t recCount() { return min(recSeq, (uint32_t)(REC_END / REC_SIZE)); }

// Coincidences over the lamp's whole life = the C of the records still in the flash (added up in the background after
// start-up) + those of records already overwritten (kept in EEPROM when their sector is erased: once in 128 min, and
// only after the first year, so about 4000 writes a year)
const uint8_t EE_LOST = 84;       // EEPROM 84-88 (count, then a mark): free between the preset in use and the fault history
uint32_t recC = 0, sumLeft = 0, sumAt = 0;   // C in the flash; records still to add up, from flash address sumAt
uint32_t lostC() { uint32_t c; EEPROM.get(EE_LOST, c); return EEPROM.read(EE_LOST + 4) == 0xC1 ? c : 0; }
void putLost(uint32_t c) { EEPROM.put(EE_LOST, c); EEPROM.update(EE_LOST + 4, 0xC1); }
uint16_t recHits(uint32_t a) {  // C of the record at flash address a (0 if none); inside an SPI transaction
  uint8_t h[18];
  flashRead(a, h, sizeof(h));
  return h[0] == REC_MARK ? rd16(h + 16) : 0;
}
void sumStart() {  // from the oldest record (the flash is a ring)
  sumLeft = recCount();
  sumAt = recWp + (sumLeft <= recWp / REC_SIZE ? 0 : REC_END) - sumLeft * REC_SIZE;
}
void sumStep() {  // a record per loop pass, oldest first (a full year: about a minute)
  SPI.beginTransaction(FLASH_SPI);
  recC += recHits(sumAt);
  SPI.endTransaction();
  sumAt += REC_SIZE;
  if (sumAt >= REC_END) sumAt = 0;
  sumLeft--;
}

void recScan() {
  uint8_t h[6];
  uint32_t bestSec = 0, bestSeq = 0;
  bool any = false;
  SPI.beginTransaction(FLASH_SPI);
  flashCmd(0xAB);
  delayMicroseconds(50);
  for (uint32_t a = 0; a < REC_END; a += 4096) {
    flashRead(a, h, 6);
    if (h[0] == REC_MARK && (!any || rd32(h + 2) > bestSeq)) { any = true; bestSeq = rd32(h + 2); bestSec = a; }
    if ((a & 0x3FFFF) == 0) __asm__ __volatile__("wdr");
  }
  if (!any) { recWp = 0; recSeq = 0; }
  else {
    uint32_t a = bestSec;
    for (; a < bestSec + 4096; a += REC_SIZE) {
      flashRead(a, h, 6);
      if (h[0] != REC_MARK) break;
      bestSeq = rd32(h + 2);
    }
    recWp = a >= REC_END ? 0 : a;
    recSeq = bestSeq + 1;
  }
  SPI.endTransaction();
}

void recWrite(uint16_t secs) {
  uint8_t r[REC_SIZE];
  memset(r, 0xFF, sizeof(r));
  uint32_t t = 0;
  bool lost = true;
  uint8_t flags = 0;
  static uint8_t i2cFails = 0;
  bool rtcOk = rtcNow(t, lost);
  if (!rtcOk) lost = true;
  if (lost) flags |= 1;
  if (fault) flags |= 2;
  flags |= faultCode << 3;
  float hpa = 0, degC = 0;
  if (!baroRead(hpa, degC)) flags |= 4;
  if (!rtcOk && (flags & 4)) { if (++i2cFails >= 3) { i2cFails = 0; i2cRecover(); baroSetup(); Serial.println(F("! I2C recovered")); } }
  else i2cFails = 0;
  r[0] = REC_MARK; r[1] = 1;
  wr32(r + 2, recSeq); wr32(r + 6, t); wr16(r + 10, secs);
  wr16(r + 12, recAcc.a); wr16(r + 14, recAcc.b); wr16(r + 16, recAcc.c); wr16(r + 18, recAcc.d);
  wr32(r + 20, (int32_t)(hpa * 1000.0)); wr16(r + 24, (int16_t)(degC * 100.0));
  wr16(r + 26, (uint16_t)(hvNow * 10.0)); wr16(r + 28, (uint16_t)(readV5() * 1000.0));
  r[30] = cfg.mode; r[31] = flags;
  SPI.beginTransaction(FLASH_SPI);
  if ((recWp & 0xFFF) == 0) {  // first record of a sector: erase it (the HV keeps being regulated meanwhile)
    // records about to go (after the first year): keep their coincidences. The sum above reads the oldest sector
    // first, within a moment of start-up, so it has always been counted in recC by now
    uint32_t gone = 0;
    for (uint32_t a = recWp; a < recWp + 4096; a += REC_SIZE) gone += recHits(a);
    if (gone) { putLost(lostC() + gone); recC -= gone; }
    flashCmd(0x06);
    digitalWriteFast(PIN_FLASH_CS, LOW); flashAddr(0x20, recWp); digitalWriteFast(PIN_FLASH_CS, HIGH);
    flashWait(500);
  }
  flashCmd(0x06);
  digitalWriteFast(PIN_FLASH_CS, LOW);
  flashAddr(0x02, recWp);
  for (uint8_t i = 0; i < REC_SIZE; i++) SPI.transfer(r[i]);
  digitalWriteFast(PIN_FLASH_CS, HIGH);
  flashWait(10);
  SPI.endTransaction();
  recSeq++;
  recWp += REC_SIZE;
  recC += recAcc.c;
  if (recWp >= REC_END) recWp = 0;
  recAcc = {0, 0, 0, 0};
}

void printRecord(const uint8_t *r) {
  Serial.print(F("rec,")); Serial.print(rd32(r + 2)); Serial.print(',');
  printTime(rd32(r + 6)); Serial.print(',');
  Serial.print(rd16(r + 10)); Serial.print(',');
  Serial.print(rd16(r + 12)); Serial.print(','); Serial.print(rd16(r + 14)); Serial.print(',');
  Serial.print(rd16(r + 16)); Serial.print(','); Serial.print(rd16(r + 18)); Serial.print(',');
  Serial.print((int32_t)rd32(r + 20) / 1000.0, 3); Serial.print(',');
  Serial.print((int16_t)rd16(r + 24) / 100.0, 2); Serial.print(',');
  Serial.print(rd16(r + 26) / 10.0, 1); Serial.print(',');
  Serial.print(rd16(r + 28) / 1000.0, 3); Serial.print(',');
  Serial.print(r[30] < 3 ? MODE_NAMES[r[30]] : "?"); Serial.print(',');
  Serial.println(r[31]);
}

// the last n records, oldest first
void recDump(uint32_t n) {
  n = min(n, recCount());
  Serial.println(F("# rec,seq,time,seconds,A,B,C,D,hPa,degC,hv_V,v5_V,mode,flags"));
  uint32_t slots = REC_END / REC_SIZE;
  uint32_t start = (recWp / REC_SIZE + slots - n) % slots;
  uint8_t r[REC_SIZE];
  for (uint32_t i = 0; i < n; i++) {
    uint32_t a = ((start + i) % slots) * REC_SIZE;
    SPI.beginTransaction(FLASH_SPI);
    flashRead(a, r, REC_SIZE);
    SPI.endTransaction();
    if (r[0] == REC_MARK) printRecord(r);
    serviceCore();
  }
  Serial.println(F("# dump done"));
}

void recErase() {
  Serial.println(F("# erasing the whole flash (up to a few minutes)"));
  SPI.beginTransaction(FLASH_SPI);
  flashCmd(0x06);
  flashCmd(0xC7);  // chip erase
  uint32_t t0 = millis();
  bool ok = flashWait(60000) || flashWait(60000) || flashWait(60000) || flashWait(60000);
  SPI.endTransaction();
  recWp = 0; recSeq = 0; recC = 0; sumLeft = 0; putLost(0);
  Serial.print(ok ? F("# erased in ") : F("# erase did not finish in ")); Serial.print((millis() - t0) / 1000);
  Serial.println(F(" s"));
}

void printRecStatus() {
  Serial.print(F("# rec ")); Serial.print(recCount()); Serial.print(F(" records, next seq "));
  Serial.print(recSeq); Serial.print(F(" at 0x")); Serial.print(recWp, HEX);
  if (sumLeft) Serial.println(F(", hits counting"));
  else { Serial.print(F(", hits ")); Serial.println(lostC() + recC); }
  if (recSeq) recDump(1);
}

// ---- serial commands ----
char line[40];
uint8_t lineLen = 0;

void printStatus() {
  Serial.print(F("# hv target ")); Serial.print(cfg.hvTarget);
  Serial.print(F(" V, now ")); Serial.print(hvNow, 1);
  if (cfg.burstOn) { Serial.print(F(" V, burst ")); Serial.print(cfg.burstOn); }
  else { Serial.print(F(" V, on ")); Serial.print((uint16_t)onCounts); }
  Serial.print(F(", mode ")); Serial.print(MODE_NAMES[cfg.mode]);
  Serial.print(F(", win ")); Serial.print(cfg.winUs);
  Serial.print(F(" us, dead ")); Serial.print(cfg.deadUs);
  Serial.print(F(" us, bright ")); Serial.print(cfg.bright);
  Serial.print(F(", fade ")); Serial.print(cfg.fade);
  Serial.print(F(", keep ")); Serial.print(cfg.keepS); Serial.print('/'); Serial.print(cfg.keepMs);
  if (cfg.keepS) { Serial.print(F(" (max gap ")); Serial.print(keepGapMax); Serial.print(F(" ms)")); }
  Serial.print(F(", pre ")); Serial.print(preCur);
  Serial.print(F(", log ")); Serial.print(cfg.logS);
  Serial.print(F(" s, fault ")); Serial.print(fault ? fault : "none");
  Serial.println(F(", fw " FW_VERSION));
}

void sweep(int from, int to, int step, int secs);

void runCommand(char *s) {
  char *cmd = strtok(s, " ");
  if (!cmd) return;
  char *a1 = strtok(nullptr, " ");
  if (!strcmp(cmd, "hv") && a1) {
    cfg.hvTarget = constrain(atol(a1), 0, (long)HV_MAX_SET);
    fault = nullptr;
    faultCode = 0;       // else the fault blink and the stopped watch would go on (2026-12-13, PROTO-2)
    hvGoodSince = 0;
    if (!cfg.hvTarget) hvStop(nullptr);
  } else if (!strcmp(cmd, "mode") && a1) {
    for (uint8_t i = 0; i < 3; i++) if (!strcmp(a1, MODE_NAMES[i])) cfg.mode = i;
  } else if (!strcmp(cmd, "win") && a1) {
    cfg.winUs = constrain(atoi(a1), 5, 5000);
  } else if (!strcmp(cmd, "dead") && a1) {
    cfg.deadUs = constrain(atoi(a1), 0, 5000);
  } else if (!strcmp(cmd, "log") && a1) {
    cfg.logS = constrain(atoi(a1), 1, 3600);
  } else if (!strcmp(cmd, "bright") && a1) {
    cfg.bright = constrain(atol(a1), 0, 65280);
    applyLook();
  } else if (!strcmp(cmd, "fade") && a1) {
    cfg.fade = constrain(atol(a1), 0, 65280);
    applyLook();
  } else if (!strcmp(cmd, "keep") && a1) {
    char *a2 = strtok(nullptr, " ");
    cfg.keepS = constrain(atoi(a1), 0, 60);
    if (a2) cfg.keepMs = constrain(atol(a2), 10, 60000);   // 2512 since v2.1: may stay on
    keepGapMax = 0;
  } else if (!strcmp(cmd, "hvon") && a1) {
    hvStop(nullptr);
    cfg.burstOn = constrain(atoi(a1), 0, (int)HV_ON_MAX);
  } else if (!strcmp(cmd, "ev") && a1) {
    evOn = !strcmp(a1, "on");
    Serial.println(evOn ? F("# ev on") : F("# ev off"));
    return;
  } else if (!strcmp(cmd, "dt") && a1) {
    dtOn = !strcmp(a1, "on");
    Serial.println(dtOn ? F("# dt on") : F("# dt off"));
    return;
  } else if (!strcmp(cmd, "kick") && a1) {
    kick((uint32_t)constrain(atoi(a1), 1, 50) * 1000);
  } else if (!strcmp(cmd, "drain")) {
    drainNow();
  } else if (!strcmp(cmd, "sweep")) {
    char *a2 = strtok(nullptr, " "), *a3 = strtok(nullptr, " "), *a4 = strtok(nullptr, " ");
    if (a1 && a2 && a3 && a4) sweep(atoi(a1), atoi(a2), atoi(a3), atoi(a4));
    return;
  } else if (!strcmp(cmd, "probe")) {
    probe();
    return;
  } else if (!strcmp(cmd, "baro")) {
    printBaro(a1 && !strcmp(a1, "coef"));
    return;
  } else if (!strcmp(cmd, "resume")) {
    resumeHV();
  } else if (!strcmp(cmd, "watch") && a1) {
    cfg.watch = !strcmp(a1, "on");
  } else if (!strcmp(cmd, "fill") && a1) {
    cfg.fill = !strcmp(a1, "on");
  } else if (!strcmp(cmd, "learn") && a1 && !strcmp(a1, "reset")) {
    learnReset();
    Serial.println(F("# learning reset"));
    return;
  } else if (!strcmp(cmd, "serial")) {
    char *a2 = strtok(nullptr, " "), *a3 = strtok(nullptr, " ");
    if (a1 && !strcmp(a1, "set")) serialSet(a2, a3 && !strcmp(a3, "force"));
    else { printSerial(); Serial.println(); }
    return;
  } else if (!strcmp(cmd, "diag")) {
    diag();
    return;
  } else if (!strcmp(cmd, "get")) {
    printCfg();
    return;
  } else if (!strcmp(cmd, "dose") && a1) {
    cfg.dose = constrain(parseFixed(a1, 5), 1UL, 65535UL);
    printCfg();
    return;
  } else if (!strcmp(cmd, "test")) {   // preview the look: a full flash like a coincidence
    char *a2 = strtok(nullptr, " ");
    if (a1 && a2) {
      tryB = constrain(atol(a1), 0, 65280);
      tryF = constrain(atol(a2), 0, 65280);
      tryUntil = millis() + darkAfterFor(tryF) + 1;
      serviceLook();   // the brightness divider's 10 nF behind 4.7 M takes about 50 ms to follow
      waitMs(150);
    }
    kick(KICK_FULL_US);
    return;
  } else if (!strcmp(cmd, "pre")) {
    preCommand(a1);
    return;
  } else if (!strcmp(cmd, "default")) {
    cfg = DEF;
    preDefaults();
    usePreset(0);
    Serial.println(F("# default (send save to keep it)"));
  } else if (!strcmp(cmd, "rec")) {
    printRecStatus();
    return;
  } else if (!strcmp(cmd, "dump")) {
    recDump(a1 && strcmp(a1, "all") ? (uint32_t)atol(a1) : recCount());
    return;
  } else if (!strcmp(cmd, "recerase")) {
    recErase();
    return;
  } else if (!strcmp(cmd, "rtc")) {
    char *a2 = strtok(nullptr, " ");
    if (a1 && a2) rtcSet(a1, a2);
    probe();
    return;
  } else if (!strcmp(cmd, "version")) {
    Serial.println(F("# fw " FW_VERSION ", built " __DATE__ " " __TIME__));
    return;
  } else if (!strcmp(cmd, "save")) {
    EEPROM.put(0, cfg);
    preSave();
    Serial.println(F("# saved"));
  } else if (strcmp(cmd, "status")) {
    return;  // anything else (including our own echoed log lines) is ignored
  }
  printStatus();
}

void serviceSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line[lineLen] = 0;
      if (lineLen) runCommand(line);
      lineLen = 0;
    } else if (lineLen < sizeof(line) - 1) {
      line[lineLen++] = c;
    }
  }
}

// ---- main loop pieces ----
// ---- tube watch (design/stardust_v2_firmware.md "管の見張り") ----
// Learns each tube's usual rate r (CPM) while the HV is good, and stops the HV when a tube goes silent for
// T = max(10 min, 20 counts at r) or discharges continuously (1,000 x r for 10 s). Warns without stopping when a
// tube counts over 100 x r in a minute, or when both count but no coincidence comes for an hour. Until the
// first hour is learned r is taken as 5 CPM (half the lowest seen on 11 M4011 / J321 tubes: the safe side).
// Not judged until the HV has been within 2 % of its target for 2 minutes; KICK edges are not counted anyway.
struct Learn { uint16_t magic; float rA, rB; uint16_t hours; };
const uint16_t LEARN_MAGIC = 0x1E01;
const uint8_t EE_LEARN = 64, EE_HIST = 96;   // EEPROM: settings at 0, learning at 64, fault history at 96
const uint8_t HIST_N = 10;                   // 10 x 8 bytes: time u32, code u8, rA u8, rB u8, spare
Learn lr = {LEARN_MAGIC, 0, 0, 0};
uint32_t firstA = 0, firstB = 0;             // counts in the first hour, before r is known
uint8_t learnMin = 0;                        // minutes since the last hourly save / in the first hour
uint32_t hvGoodSince = 0, lastHitA = 0, lastHitB = 0, warnBusy = 0, warnNoC = 0;
uint16_t winA = 0, winB = 0;                 // counts in the current 10-s window
uint8_t winS = 0;
uint8_t mA[60], mB[60], mC[60], mIdx = 0, mFill = 0;   // the last hour, one value a minute (capped at 255)
uint8_t armedMin = 0;                        // minutes the watch has been armed (capped)

static inline float rEff(float r) { return lr.hours ? max(r, 1.0f) : 5.0f; }

bool watchArmed() {
  return cfg.watch && cfg.hvTarget && !faultCode && hvGoodSince && millis() - hvGoodSince > 120000UL;
}

void histAdd(uint8_t code) {
  uint32_t t = 0;
  bool lost;
  rtcNow(t, lost);
  uint8_t head = EEPROM.read(EE_HIST - 1) % HIST_N;
  uint8_t e[8] = {(uint8_t)t, (uint8_t)(t >> 8), (uint8_t)(t >> 16), (uint8_t)(t >> 24), code,
                  (uint8_t)min(rEff(lr.rA), 255.0f), (uint8_t)min(rEff(lr.rB), 255.0f), 0};
  for (uint8_t i = 0; i < 8; i++) EEPROM.update(EE_HIST + head * 8 + i, e[i]);
  EEPROM.update(EE_HIST - 1, (head + 1) % HIST_N);
}

void trip(uint8_t code, const char *why) {
  faultCode = code;
  histAdd(code);
  hvStop(why);
}

void resumeHV() {
  if (!faultCode) return;
  faultCode = 0;
  fault = nullptr;
  cfg.hvTarget = resumeTarget;
  hvGoodSince = 0;
  Serial.println(F("# resumed"));
}

// every second, with that second's counts
void watchSecond(uint16_t a, uint16_t b) {
  uint32_t now = millis();
  bool good = cfg.hvTarget && fabs(hvNow - cfg.hvTarget) < cfg.hvTarget * 0.02;
  if (!good) hvGoodSince = 0;
  else if (!hvGoodSince) hvGoodSince = now;
  if (a) lastHitA = now;
  if (b) lastHitB = now;
  if (!watchArmed()) { lastHitA = lastHitB = now; winA = winB = winS = 0; return; }
  uint32_t tA = max(600UL, (uint32_t)(1200.0 / rEff(lr.rA))) * 1000UL;
  uint32_t tB = max(600UL, (uint32_t)(1200.0 / rEff(lr.rB))) * 1000UL;
  bool sA = now - lastHitA > tA, sB = now - lastHitB > tB;
  if (sA && sB) { trip(3, "both tubes silent"); return; }
  if (sA) { trip(1, "tube A silent"); return; }
  if (sB) { trip(2, "tube B silent"); return; }
  winA += a; winB += b;
  if (++winS >= 10) {
    if (winA > rEff(lr.rA) * 1000.0 / 6.0) { trip(5, "tube A discharging continuously"); return; }
    if (winB > rEff(lr.rB) * 1000.0 / 6.0) { trip(5, "tube B discharging continuously"); return; }
    winA = winB = winS = 0;
  }
}

// every minute, with that minute's counts
void watchMinute(uint16_t a, uint16_t b, uint16_t c) {
  mA[mIdx] = min(a, (uint16_t)255); mB[mIdx] = min(b, (uint16_t)255); mC[mIdx] = min(c, (uint16_t)255);
  mIdx = (mIdx + 1) % 60;
  if (mFill < 60) mFill++;
  if (!watchArmed()) { armedMin = 0; return; }
  if (armedMin < 255) armedMin++;
  // balance, independent of learning (a tube put in the wrong way round may still count now and then, and would
  // otherwise be learned as its normal rate): over the last 10 armed minutes one tube 80 or more (8 CPM; normal
  // tubes give 13-17) while the other gives under 30 (3 CPM). A source held to one tube still leaves the other
  // well above 3 CPM.
  if (armedMin >= 10) {
    uint16_t a10 = 0, b10 = 0;
    for (uint8_t i = 0; i < 10; i++) { uint8_t k = (mIdx + 59 - i) % 60; a10 += mA[k]; b10 += mB[k]; }
    // floor: before learning 30 in 10 min (3 CPM; normal tubes give 130-170), after it a fifth of the learned
    // rate. Catches both tubes in the wrong way round when they still count now and then, before the first
    // hour's learning could take that as normal.
    float fA = lr.hours ? 2 * lr.rA : 30, fB = lr.hours ? 2 * lr.rB : 30;
    bool lowA = a10 < fA, lowB = b10 < fB;
    if (lowA && lowB) { trip(3, "both tubes count too little"); return; }
    if (lowA) { trip(1, "tube A counts too little"); return; }
    if (lowB) { trip(2, "tube B counts too little"); return; }
    if (b10 >= 80 && a10 < 30) { trip(1, "tube A counts far less than tube B"); return; }
    if (a10 >= 80 && b10 < 30) { trip(2, "tube B counts far less than tube A"); return; }
  }
  uint32_t now = millis();
  if ((a > 100 * rEff(lr.rA) || b > 100 * rEff(lr.rB)) && now - warnBusy > 600000UL) {
    warnBusy = now;
    Serial.println(F("! very many counts (a strong source nearby?)"));
  }
  if (cfg.mode != RAD && mFill >= 60 && now - warnNoC > 3600000UL) {
    uint16_t sa = 0, sb = 0, sc = 0;
    for (uint8_t i = 0; i < 60; i++) { sa += mA[i]; sb += mB[i]; sc += mC[i]; }
    if (sa && sb && !sc) { warnNoC = now; Serial.println(F("! no coincidence for an hour (tubes apart?)")); }
  }
  // learning: the first hour's average, then an exponential average with a time constant of a day
  if (!lr.hours) {
    firstA += a; firstB += b;
    if (++learnMin >= 60) {
      lr.rA = firstA / 60.0; lr.rB = firstB / 60.0; lr.hours = 1; learnMin = 0;
      EEPROM.put(EE_LEARN, lr);
    }
    return;
  }
  lr.rA += (a - lr.rA) / 1440.0;
  lr.rB += (b - lr.rB) / 1440.0;
  // saved once a day: every hour would wear the EEPROM cell out (100k writes) in about 11 years
  if (++learnMin >= 60) { learnMin = 0; if (lr.hours < 65535) lr.hours++; if (lr.hours % 24 == 0) EEPROM.put(EE_LEARN, lr); }
}

void learnReset() {
  lr = {LEARN_MAGIC, 0, 0, 0};
  firstA = firstB = 0; learnMin = 0;
  EEPROM.put(EE_LEARN, lr);
}

// fault blink: every 10 s, code + 1 short flashes (A 2, B 3, both 4, HV 5) (KICK 50 ms, DRAIN 300 ms), or one long (1 s) for code 5
uint32_t blinkNext = 0;
uint8_t blinkStep = 0;   // 0 = idle; odd = lit, even = dark
void serviceFaultBlink() {
  uint32_t now = millis();
  if (!faultCode) {
    if (blinkStep) { digitalWriteFast(PIN_KICK, LOW); digitalWriteFast(PIN_DRAIN, LOW); kickMask = false; blinkStep = 0; }
    return;
  }
  if ((int32_t)(now - blinkNext) < 0) return;
  uint8_t n = faultCode == 5 ? 1 : faultCode + 1;   // never one short flash: that looks like a cosmic ray
  if (blinkStep >= 2 * n) {   // sequence done: wait for the next 10 s
    digitalWriteFast(PIN_DRAIN, LOW);
    kickMask = false;
    blinkStep = 0;
    blinkNext = now + 10000UL;
    return;
  }
  blinkStep++;
  kickMask = true;
  if (blinkStep & 1) {
    digitalWriteFast(PIN_DRAIN, LOW);
    digitalWriteFast(PIN_KICK, HIGH);
    blinkNext = now + (faultCode == 5 ? 1000 : 50);
  } else {
    digitalWriteFast(PIN_KICK, LOW);
    digitalWriteFast(PIN_DRAIN, HIGH);
    blinkNext = now + 300;
  }
}

// ---- serial number (USERROW, kept through chip erase) and the chip's own ID ----
#include <USERSIG.h>
const uint8_t SN_LEN = 15;

void printSerial() {
  Serial.print(F("sn="));
  if (USERSIG.read(0) == 0xFF) Serial.print(F("none"));
  else for (uint8_t i = 0; i < SN_LEN && USERSIG.read(i) && USERSIG.read(i) != 0xFF; i++) Serial.print((char)USERSIG.read(i));
  Serial.print(F(",id="));
  volatile uint8_t *id = &SIGROW.SERNUM0;
  for (uint8_t i = 0; i < 10; i++) printHex(id[i]);
}

void serialSet(char *sn, bool force) {
  if (!sn) return;
  if (USERSIG.read(0) != 0xFF && !force) { Serial.println(F("# serial already set (add force to change)")); return; }
  uint8_t n = min((uint8_t)strlen(sn), SN_LEN);
  for (uint8_t i = 0; i < n; i++) USERSIG.write(i, sn[i]);
  USERSIG.write(n, 0);
  Serial.print(F("# serial set, ")); printSerial(); Serial.println();
}

// ---- support line: everything needed to tell a dead tube from a wiring or HV problem ----
void diag() {
  uint16_t a10 = 0, b10 = 0, a60 = 0, b60 = 0, c60 = 0;
  for (uint8_t i = 0; i < mFill; i++) {
    uint8_t k = (mIdx + 60 - 1 - i) % 60;
    if (i < 10) { a10 += mA[k]; b10 += mB[k]; }
    a60 += mA[k]; b60 += mB[k]; c60 += mC[k];
  }
  uint8_t m10 = min(mFill, (uint8_t)10), m60 = mFill;
  Serial.print(F("diag,")); printSerial();
  Serial.print(F(",fw=" FW_VERSION ",up=")); Serial.print(millis() / 1000);
  Serial.print(F(",hv=")); Serial.print(cfg.hvTarget ? cfg.hvTarget : resumeTarget); Serial.print('/');
  Serial.print(hvNow, 1);
  Serial.print(F(",cpmA10=")); Serial.print(m10 ? a10 / (float)m10 : 0, 1);
  Serial.print(F(",cpmB10=")); Serial.print(m10 ? b10 / (float)m10 : 0, 1);
  Serial.print(F(",cpmA60=")); Serial.print(m60 ? a60 / (float)m60 : 0, 1);
  Serial.print(F(",cpmB60=")); Serial.print(m60 ? b60 / (float)m60 : 0, 1);
  Serial.print(F(",cpmC60=")); Serial.print(m60 ? c60 / (float)m60 : 0, 2);
  Serial.print(F(",min=")); Serial.print(m60);
  Serial.print(F(",rA=")); Serial.print(lr.rA, 1); Serial.print(F(",rB=")); Serial.print(lr.rB, 1);
  Serial.print(F(",learned_h=")); Serial.print(lr.hours);
  Serial.print(F(",watch=")); Serial.print(cfg.watch ? (watchArmed() ? F("armed") : F("waiting")) : F("off"));
  Serial.print(F(",fault=")); Serial.print(faultCode); Serial.print(':'); Serial.print(fault ? fault : "none");
  Serial.print(F(",mode=")); Serial.print(MODE_NAMES[cfg.mode]);
  Serial.print(F(",v5=")); Serial.println(readV5(), 2);
  uint8_t head = EEPROM.read(EE_HIST - 1) % HIST_N;
  for (uint8_t i = 0; i < HIST_N; i++) {   // newest first
    uint8_t k = (head + HIST_N - 1 - i) % HIST_N;
    uint8_t e[8];
    for (uint8_t j = 0; j < 8; j++) e[j] = EEPROM.read(EE_HIST + k * 8 + j);
    if (e[4] == 0 || e[4] == 0xFF) continue;
    Serial.print(F("diag_fault,")); printTime(rd32(e)); Serial.print(F(",code=")); Serial.print(e[4]);
    Serial.print(F(",rA=")); Serial.print(e[5]); Serial.print(F(",rB=")); Serial.println(e[6]);
  }
}

// one machine-readable line with every setting, for the Web page
void printCfg() {
  Serial.print(F("cfg,")); printSerial();
  Serial.print(F(",fw=" FW_VERSION ",hv=")); Serial.print(cfg.hvTarget);
  Serial.print(F(",mode=")); Serial.print(MODE_NAMES[cfg.mode]);
  Serial.print(F(",bright=")); Serial.print(cfg.bright); Serial.print(F(",fade=")); Serial.print(cfg.fade);
  Serial.print(F(",pre=")); Serial.print(preCur); Serial.print('/'); Serial.print(preN);
  Serial.print(F(",win=")); Serial.print(cfg.winUs);
  Serial.print(F(",dead=")); Serial.print(cfg.deadUs); Serial.print(F(",log=")); Serial.print(cfg.logS);
  Serial.print(F(",keep=")); Serial.print(cfg.keepS); Serial.print('/'); Serial.print(cfg.keepMs);
  Serial.print(F(",watch=")); Serial.print(cfg.watch);
  Serial.print(F(",fill=")); Serial.print(cfg.fill ? 1 : 0);
  Serial.print(F(",dose=")); Serial.print(cfg.dose / 100000.0, 5);
  Serial.print(F(",fault=")); Serial.println(faultCode);
}

void collect();

void tick() {
  static uint32_t lastCollect = 0;
  serviceCore();
  if (millis() - lastCollect >= 1000) {
    lastCollect += 1000;
    if (millis() - lastCollect >= 1000) lastCollect = millis();
    collect();
    watchSecond(secAcc.a, secAcc.b);
    secAcc = {0, 0, 0, 0};
  }
  serviceFaultBlink();
  while (evTail != evHead) {
    Serial.print(F("e,")); Serial.println(evBuf[evTail]);
    evTail = (evTail + 1) & 31;
  }
  while (dtTail != dtHead) {
    Serial.print(F("dt,")); Serial.println(dtBuf[dtTail]);
    dtTail = (dtTail + 1) & 15;
  }
  serviceKeep();
  serviceButton();
  serviceSerial();
}

void takeCounts(uint16_t &a, uint16_t &b, uint16_t &c, uint16_t &d) {
  noInterrupts();
  a = hitsA; b = hitsB; c = coinc; d = delayed;
  hitsA = hitsB = coinc = delayed = 0;
  interrupts();
}

// moves the interrupt counters into the serial log's and the flash record's sums (each clears its own)
void collect() {
  uint16_t a, b, c, d;
  takeCounts(a, b, c, d);
  logAcc.a += a; logAcc.b += b; logAcc.c += c; logAcc.d += d;
  recAcc.a += a; recAcc.b += b; recAcc.c += c; recAcc.d += d;
  secAcc.a += a; secAcc.b += b;
}

void takeLog(uint16_t &a, uint16_t &b, uint16_t &c, uint16_t &d) {
  collect();
  a = logAcc.a; b = logAcc.b; c = logAcc.c; d = logAcc.d;
  logAcc = {0, 0, 0, 0};
}

void sweep(int from, int to, int step, int secs) {
  if (step <= 0 || secs <= 0) return;
  Serial.println(F("# sweep: V,A,B (counts in the window),cpmA,cpmB"));
  for (int v = from; v <= to; v += step) {
    cfg.hvTarget = min(v, (int)HV_MAX_SET);
    uint32_t t = millis();
    while (millis() - t < 5000) tick();  // settle
    uint16_t a, b, c, d;
    takeLog(a, b, c, d);
    t = millis();
    while (millis() - t < (uint32_t)secs * 1000) tick();
    takeLog(a, b, c, d);
    Serial.print(v); Serial.print(','); Serial.print(a); Serial.print(','); Serial.print(b); Serial.print(',');
    Serial.print(a * 60.0 / secs, 1); Serial.print(','); Serial.println(b * 60.0 / secs, 1);
    if (fault) break;
  }
  Serial.println(F("# sweep done (hv left at the last step; send hv <V> to change)"));
}

void setup() {
  Settings saved;
  EEPROM.get(0, saved);
  if (saved.magic == MAGIC) cfg = saved;  // a saved HV target starts the lamp on its own; first boot stays at 0
  Learn l;
  EEPROM.get(EE_LEARN, l);
  if (l.magic == LEARN_MAGIC) lr = l;

  digitalWriteFast(PIN_KICK, LOW);   pinMode(PIN_KICK, OUTPUT);
  digitalWriteFast(PIN_DRAIN, LOW);  pinMode(PIN_DRAIN, OUTPUT);
  digitalWriteFast(PIN_KEEP, LOW);   pinMode(PIN_KEEP, OUTPUT);
  digitalWriteFast(PIN_OUT, LOW);    pinMode(PIN_OUT, OUTPUT);
  digitalWriteFast(PIN_FLASH_CS, HIGH); pinMode(PIN_FLASH_CS, OUTPUT);
  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_RTC_INT, INPUT);   // 10k pull-up on the board
  pinMode(PIN_TUBE_A, INPUT);
  pinMode(PIN_TUBE_B, INPUT);
  pinMode(PIN_V5, INPUT);
  hvSetup();
  pwmSetup(TCB0, PIN_FADE);
  pwmSetup(TCB1, PIN_BRIGHT);
  applyLook();
  analogReference(INTERNAL1V5);

  Serial.begin(115200, SERIAL_HALF_DUPLEX);
  PORTB.PIN2CTRL |= PORT_PULLUPEN_bm;

  i2cRecover();   // also the first Wire.begin()
  SPI.swap(1);  // SPI0 on PC0 (SCK), PC1 (MISO), PC2 (MOSI)
  SPI.begin();
  rtcSetup();
  baroSetup();
  recScan();
  sumStart();
  preLoad();
  preSchedule();

  attachInterrupt(digitalPinToInterrupt(PIN_TUBE_A), onTubeA, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_TUBE_B), onTubeB, FALLING);

  Serial.println(F("# stardust v2, fw " FW_VERSION));
  printStatus();
  Serial.println(F("# t_s,hv_V,on,A,B,C,D,v5_V,mode"));
  _PROTECTED_WRITE(WDT.CTRLA, WDT_PERIOD_2KCLK_gc);  // watchdog, about 2 s
  set_sleep_mode(SLEEP_MODE_IDLE);  // CPU stops, timers / pins / USART keep running; any interrupt wakes it
  sleep_enable();
  blinkMode();
}

void loop() {
  static uint32_t lastLog = millis(), lastRec = millis();
  tick();
  if (sumLeft) sumStep();
  if (millis() - lastRec >= REC_S * 1000UL) {  // one flash record a minute
    lastRec += REC_S * 1000UL;
    collect();
    watchMinute(recAcc.a, recAcc.b, recAcc.c);
    recWrite(REC_S);
    preSchedule();
  }
  if (millis() - lastLog >= (uint32_t)cfg.logS * 1000) {
    lastLog += (uint32_t)cfg.logS * 1000;
    if (millis() - lastLog >= (uint32_t)cfg.logS * 1000) lastLog = millis();
    uint16_t a, b, c, d;
    takeLog(a, b, c, d);
    Serial.print(millis() / 1000); Serial.print(',');
    Serial.print(hvNow, 1); Serial.print(',');
    if (cfg.burstOn) { Serial.print(allMs ? (uint16_t)(runEq * 1000 / allMs) : 0); runEq = 0; allMs = 0; }
    else Serial.print((uint16_t)onCounts);
    Serial.print(',');
    Serial.print(a); Serial.print(','); Serial.print(b); Serial.print(',');
    Serial.print(c); Serial.print(','); Serial.print(d); Serial.print(',');
    Serial.print(readV5(), 2); Serial.print(',');
    Serial.println(MODE_NAMES[cfg.mode]);
  }
  // Nothing timed by polling micros() is running: sleep until the next interrupt (the millis tick wakes
  // us every ms, a tube hit or a serial byte sooner)
  if (!kickOn && !maskOn && !drainOn && !drainPending && !outOn && !keepOn) sleep_cpu();
}

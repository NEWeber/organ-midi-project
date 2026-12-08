#include <Wire.h>
#include <string.h>   // for memcpy

// MIDI
#define NOTE_ON_CMD   0x94   // channel 5
#define NOTE_OFF_CMD  0x84
#define BUTTON_ON_CMD   0x95   // channel 6, on their own channel
#define BUTTON_OFF_CMD  0x85
#define NOTE_VELOCITY 127

// Pedal keys
#define LOWEST_NOTE 36
#define NUM_KEYS    32

// ============ Expression pedals ============
struct ExpressionPedal {
  uint8_t  pin;
  uint8_t  cc;
  int      rawMin;     // measured: pedal fully back
  int      rawMax;     // measured: pedal fully forward
  int      filt;       // EMA state, raw units
  int      lastOut;    // last transmitted 7-bit value; -1 = none yet
  uint32_t lastSentAt;
};

ExpressionPedal leftExpr  = { A0, 1, 284, 698, 0, -1, 0 };
ExpressionPedal rightExpr = { A1, 2, 340, 639, 0, -1, 0 };

const uint8_t  CC_DEADBAND   = 1;    // 7-bit counts; ~2.4 ADC counts on the right pedal
const uint16_t CC_MIN_GAP_MS = 8;    // ≤125 msgs/sec per pedal
const uint8_t  EMA_SHIFT     = 2;    // alpha = 1/4
const uint8_t  CC_CHANNEL    = 0;    // 0 = MIDI channel 1

const int midiSerialRate = 31250;

// Your existing pin list
const int c2Pin = 22;
const int c2SharpPin = 10; //Fix for bad wire, old wire stll on D23
const int d2Pin = 24;
const int d2SharpPin = 25;
const int e2Pin = 26;
const int f2Pin = 27;
const int f2SharpPin = 28;
const int g2Pin = 29;
const int g2SharpPin = 30;
const int a2Pin = 31;
const int a2SharpPin = 32;
const int b2Pin = 33;
const int c3Pin = 34;
const int c3SharpPin = 35;
const int d3Pin = 36;
const int d3SharpPin = 37;
const int e3Pin = 38;
const int f3Pin = 39;
const int f3SharpPin = 9; //Fix for bad wire, old wire stll on D40
const int g3Pin = 41;
const int g3SharpPin = 42;
const int a3Pin = 43;
const int a3SharpPin = 44;
const int b3Pin = 45;
const int c4Pin = 46;
const int c4SharpPin = 47;
const int d4Pin = 48;
const int d4SharpPin = 49;
const int e4Pin = 50;
const int f4Pin = 51;
const int f4SharpPin = 52;
const int g4Pin = 53;

const int pedalNotes[NUM_KEYS] = {
  c2Pin, c2SharpPin, d2Pin, d2SharpPin, e2Pin, f2Pin, f2SharpPin, g2Pin,
  g2SharpPin, a2Pin, a2SharpPin, b2Pin, c3Pin, c3SharpPin, d3Pin, d3SharpPin,
  e3Pin, f3Pin, f3SharpPin, g3Pin, g3SharpPin, a3Pin, a3SharpPin, b3Pin,
  c4Pin, c4SharpPin, d4Pin, d4SharpPin, e4Pin, f4Pin, f4SharpPin, g4Pin
};

boolean keyPressed[NUM_KEYS];
byte keyToMidiMap[NUM_KEYS];

// Buttons / pistons
const int numButtons = 7;
const int pedalForward = 2;
const int button1Pin = 3;
const int button2Pin = 4;
const int button3Pin = 5;
const int button4Pin = 6;
const int button5Pin = 7;
const int button6Pin = 8;

const int buttons[numButtons] = {
  pedalForward, button1Pin, button2Pin, button3Pin,
  button4Pin, button5Pin, button6Pin
};

// ---- Debounce ----
const unsigned int DEBOUNCE_MS = 25;   // 15–30 ms; raise if it still double-fires

struct DebouncedInput {
  uint8_t  pin;
  bool     stable;        // debounced state: true = pressed
  bool     raw;           // most recent raw sample
  uint32_t rawChangedAt;  // millis() when raw last changed
};

DebouncedInput dbButtons[numButtons];
byte buttonToMidiMap[numButtons];

// ----- New state tracking for the three slaves -----
byte slaveStates[3][8];
byte prevSlaveStates[3][8];

void setup() {
  int note = LOWEST_NOTE;
  for (int i = 0; i < NUM_KEYS; i++) {
    keyPressed[i] = false;
    keyToMidiMap[i] = note++;
    pinMode(pedalNotes[i], INPUT_PULLUP);
  }

  for (int i = 0; i < numButtons; i++) {
    pinMode(buttons[i], INPUT_PULLUP);
    buttonToMidiMap[i] = i + 3;
  
    dbButtons[i].pin          = buttons[i];
    dbButtons[i].stable       = false;
    dbButtons[i].raw          = false;
    dbButtons[i].rawChangedAt = millis();
  }
  

  beginExpression(leftExpr);
  beginExpression(rightExpr);

  memset(slaveStates, 0, sizeof(slaveStates));
  memset(prevSlaveStates, 0, sizeof(prevSlaveStates));

  Wire.begin();                 // master
  // Wire.setClock(100000);     // optional, if you have I2C reliability issues

  Serial1.begin(midiSerialRate);
  Serial.begin(9600);

  // Optional: send all-notes-off on startup
  sendAllNotesOff();
}

void loop() {
  // ----- Local pedals (unchanged) -----
  for (int noteCounter = 0; noteCounter < NUM_KEYS; noteCounter++) {
    if ((digitalRead(pedalNotes[noteCounter]) == LOW) && !keyPressed[noteCounter]) {
      keyPressed[noteCounter] = true;
      localNoteOn(noteCounter);
    } else if ((digitalRead(pedalNotes[noteCounter]) == HIGH) && keyPressed[noteCounter]) {
      keyPressed[noteCounter] = false;
      localNoteOff(noteCounter);
    }
  }

  // ----- Buttons / pistons as note on/off -----
  for (int i = 0; i < numButtons; i++) {
    bool pressed;
    if (debounceEdge(dbButtons[i], pressed)) {
      if (pressed) {
        Serial1.write(BUTTON_ON_CMD);
        Serial1.write(buttonToMidiMap[i]);
        Serial1.write(NOTE_VELOCITY);
      } else {
        Serial1.write(BUTTON_OFF_CMD);
        Serial1.write(buttonToMidiMap[i]);
        Serial1.write(0);
      }
    }
  }  

  // ----- Expression pedals (unchanged) -----
  handleExpression(leftExpr);
  handleExpression(rightExpr);

  static uint8_t tick = 0;
  if (++tick >= 3) {
    tick = 0;
    queryKeyboardState(1, 1);
    queryKeyboardState(2, 2);
    queryKeyboardState(3, 3);
  }
  delay(2);
}

// ---------- Local pedal MIDI ----------
void localNoteOn(int noteNum) {
  Serial1.write(NOTE_ON_CMD);
  Serial1.write(keyToMidiMap[noteNum]);
  Serial1.write(NOTE_VELOCITY);
}

void localNoteOff(int noteNum) {
  Serial1.write(NOTE_OFF_CMD);
  Serial1.write(keyToMidiMap[noteNum]);
  Serial1.write(0);            // velocity 0 is cleaner for note-off
}

void beginExpression(ExpressionPedal &p) {
  pinMode(p.pin, INPUT);
  p.filt       = analogRead(p.pin);
  p.lastOut    = -1;
  p.lastSentAt = 0;
}

void handleExpression(ExpressionPedal &p) {
  int raw = analogRead(p.pin);

  p.filt += (raw - p.filt) >> EMA_SHIFT;          // smooth

  int out = map(p.filt, p.rawMin, p.rawMax, 0, 127);
  out = constrain(out, 0, 127);

  if (p.lastOut >= 0 && abs(out - p.lastOut) < CC_DEADBAND) return;

  uint32_t now = millis();
  if (p.lastOut >= 0 && (now - p.lastSentAt) < CC_MIN_GAP_MS) return;

  Serial1.write(0xB0 | CC_CHANNEL);
  Serial1.write(p.cc);
  Serial1.write(out);

  p.lastOut    = out;
  p.lastSentAt = now;
}

// ---------- New slave state protocol ----------
void queryKeyboardState(int slaveAddress, int midiChannel) {
  // Just request the 8 bytes. No preceding write needed.
  if (Wire.requestFrom(slaveAddress, 8) != 8) {
    return;
  }

  int idx = slaveAddress - 1;
  for (int i = 0; i < 8; i++) {
    slaveStates[idx][i] = Wire.read();
  }

  sendStateChanges(idx, midiChannel, 36);
  memcpy(prevSlaveStates[idx], slaveStates[idx], 8);
}

void sendStateChanges(int slaveIndex, int midiChannel, int baseNote) {
  for (int byteIdx = 0; byteIdx < 8; byteIdx++) {
    byte diff = slaveStates[slaveIndex][byteIdx] ^ prevSlaveStates[slaveIndex][byteIdx];
    for (int bit = 0; bit < 8; bit++) {
      if (diff & (1 << bit)) {
        int noteIndex = byteIdx * 8 + bit;
        if (noteIndex >= 61) continue;

        int note = baseNote + noteIndex;
        bool nowOn = (slaveStates[slaveIndex][byteIdx] & (1 << bit)) != 0;

        byte cmd = nowOn ? (0x90 + midiChannel - 1)
                         : (0x80 + midiChannel - 1);
        Serial1.write(cmd);
        Serial1.write(note);
        Serial1.write(nowOn ? NOTE_VELOCITY : 0);
      }
    }
  }
}

void sendAllNotesOff() {
  // Explicit note-offs (more reliable than CC 123 on some simulators)
  for (int ch = 0; ch < 5; ch++) {          // channels 1–5
    byte noteOffCmd = 0x80 + ch;
    for (int note = 0; note < 128; note++) {
      Serial1.write(noteOffCmd);
      Serial1.write(note);
      Serial1.write(0);
    }
  }

  // Also clear the master’s idea of slave state
  // so the next poll doesn’t re-trigger notes that are still held
  memset(slaveStates, 0, sizeof(slaveStates));
  memset(prevSlaveStates, 0, sizeof(prevSlaveStates));

  // Optional: clear local pedal state too
  for (int i = 0; i < NUM_KEYS; i++) {
    keyPressed[i] = false;
  }
}

// Call once per loop(). Returns true exactly once per confirmed edge.
bool debounceEdge(DebouncedInput &in, bool &pressedOut) {
  bool nowRaw = (digitalRead(in.pin) == LOW);   // INPUT_PULLUP, active low

  if (nowRaw != in.raw) {
    in.raw = nowRaw;
    in.rawChangedAt = millis();                 // restart the settle timer
  }

  if (in.raw != in.stable && (millis() - in.rawChangedAt) >= DEBOUNCE_MS) {
    in.stable = in.raw;                         // contact has been quiet long enough
    pressedOut = in.stable;
    return true;
  }
  return false;
}

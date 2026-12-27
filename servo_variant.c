/*
 * 3-floor elevator - bare ATmega32 (no kit)
 *
 * F_CPU must match the chip's real clock:
 *   1000000UL  = factory-default internal clock (no crystal)
 *   8000000UL  = internal 8 MHz fuses, or 8 MHz crystal
 *   16000000UL = 16 MHz crystal + external crystal fuses
 * CHECK: at power-up the LED blinks 3 times, 1 second per blink.
 * Much faster or slower than that = F_CPU is wrong.
 *
 * WIRING
 *   PB0 PB1 PB2   IR sensor OUT, floor 1 / 2 / 3
 *   PD0 PD1 PD2   push buttons floor 1 / 2 / 3, other leg to GND
 *   PD3           emergency push button, other leg to GND
 *   PC0 / PC1     LCD I2C backpack SCL / SDA
 *   PC2 / PC3     H-bridge IN1 / IN2
 *   PD4           servo signal (door)
 *   PD5           H-bridge ENA (remove the ENA jumper)
 *   PA0..PA6      7-segment a b c d e f g, 220-330 ohm on each
 *   PD7           LED through 330 ohm to GND
 *
 * TEST MODE: hold the emergency button at power-up until the 3 blinks finish.
 *            No limits in test mode: release the button before the shaft ends.
 */

#ifndef F_CPU
#define F_CPU 1000000UL          /* must be ABOVE <util/delay.h> */
#endif

#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>
#include <stdint.h>

/* ================= SETTINGS ================= */

#define SPEED_UP           180   /* 0-255, lifts the cabin */
#define SPEED_DOWN          75   /* 0-255, slower: the weight helps the motor */
#define KICK_DOWN          160   /* short push so the motor starts at low speed */
#define KICK_MS             60
#define MOVE_TIMEOUT_MS  20000U  /* longest allowed trip */
#define ARRIVED_MS        2000U
#define TOGETHER_MS        300U  /* presses this close together count as simultaneous */

#define IR_ACTIVE_LOW        1   /* 1: sensor gives 0 when it sees the cabin */
#define SEG_COMMON_ANODE     1   /* 0: common cathode, 1: common anode */

/* ================= PINS ================= */

#define IR_MASK    ((1 << PB0) | (1 << PB1) | (1 << PB2))
#define BTN_MASK   ((1 << PD0) | (1 << PD1) | (1 << PD2))
#define EMERGENCY  PD3
#define SERVO_PIN  PD4
#define MOTOR_EN   PD5           /* OC1A */
#define LED        PD7
#define MOTOR_IN1  PC2
#define MOTOR_IN2  PC3
#define MOTOR_REVERSE 1          /* swaps up and down: 0 or 1 */

#define GOING_DOWN 0
#define GOING_UP   1

static uint8_t lcdAddr = 0;      /* 0 = LCD not found, run without it */

/* ================= I2C (can never freeze the program) ================= */

#define I2C_FREQ 50000UL

static uint8_t I2C_wait(void)
{
    uint8_t i;
    for (i = 0; i < 200; i++)
    {
        if (TWCR & (1 << TWINT))
            return 1;
        _delay_us(10);
    }
    return 0;
}

static void I2C_init(void)
{
    PORTC |= (1 << PC0) | (1 << PC1);
    TWSR = 0;
    TWBR = (uint8_t)((F_CPU / I2C_FREQ - 16) / 2);
    TWCR = (1 << TWEN);
}

/* Returns 1 only if the LCD answered */
static uint8_t I2C_send(uint8_t addr, uint8_t data)
{
    uint8_t ok = 0;
    uint8_t i;

    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    if (I2C_wait())
    {
        TWDR = addr << 1;
        TWCR = (1 << TWINT) | (1 << TWEN);
        if (I2C_wait() && (TWSR & 0xF8) == 0x18)
        {
            TWDR = data;
            TWCR = (1 << TWINT) | (1 << TWEN);
            if (I2C_wait() && (TWSR & 0xF8) == 0x28)
                ok = 1;
        }
        TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWSTO);
        for (i = 0; i < 100 && (TWCR & (1 << TWSTO)); i++)
            _delay_us(10);
    }

    if (!ok)
    {
        TWCR = 0;                /* reset the I2C hardware */
        TWCR = (1 << TWEN);
    }
    return ok;
}

/* ================= LCD ================= */

#define LCD_RS        0x01
#define LCD_EN        0x04
#define LCD_BACKLIGHT 0x08

static void LCD_raw(uint8_t value)
{
    if (lcdAddr && !I2C_send(lcdAddr, value))
        lcdAddr = 0;
}

static void LCD_write4(uint8_t data, uint8_t rs)
{
    uint8_t value = (data & 0xF0) | LCD_BACKLIGHT;

    if (rs)
        value |= LCD_RS;

    LCD_raw(value);
    LCD_raw(value | LCD_EN);
    LCD_raw(value);
    _delay_us(50);
}

static void LCD_send(uint8_t data, uint8_t rs)
{
    LCD_write4(data, rs);
    LCD_write4(data << 4, rs);
}

static void LCD_init(void)
{
    /* Backpacks use one of these two addresses */
    if (I2C_send(0x27, LCD_BACKLIGHT))
        lcdAddr = 0x27;
    else if (I2C_send(0x3F, LCD_BACKLIGHT))
        lcdAddr = 0x3F;
    else
    {
        lcdAddr = 0;
        return;
    }

    _delay_ms(50);
    LCD_write4(0x30, 0);
    _delay_ms(5);
    LCD_write4(0x30, 0);
    _delay_us(150);
    LCD_write4(0x30, 0);
    _delay_us(150);
    LCD_write4(0x20, 0);

    LCD_send(0x28, 0);
    LCD_send(0x0C, 0);
    LCD_send(0x06, 0);
    LCD_send(0x01, 0);
    _delay_ms(2);
}

/* Writes a full 16-character line, so no clearing is needed */
static void LCD_line(uint8_t command, const char *text)
{
    uint8_t i;

    LCD_send(command, 0);
    for (i = 0; i < 16; i++)
        LCD_send(*text ? *text++ : ' ', 1);
}

static void LCD_show(const char *line1, const char *line2)
{
    if (!lcdAddr)
        LCD_init();              /* try again if it was lost */
    if (!lcdAddr)
        return;

    LCD_line(0x80, line1);
    LCD_line(0xC0, line2);
}

/* ================= 7-SEGMENT AND LED ================= */

#define SEG_DASH 0x40            /* g only  = floor unknown */
#define SEG_E    0x79            /* E = emergency or error */

static void segRaw(uint8_t segments)
{
    if (SEG_COMMON_ANODE)
        segments = ~segments;
    PORTA = (PORTA & 0x80) | (segments & 0x7F);
}

static void segFloor(uint8_t floor)
{
    static const uint8_t digit[4] = { SEG_DASH, 0x06, 0x5B, 0x4F };
    segRaw(digit[floor]);
}

static void ledOn(void)  { PORTD |=  (1 << LED); }
static void ledOff(void) { PORTD &= ~(1 << LED); }

/* ================= INPUTS ================= */

/* Floor 1-3, or 0 when no sensor sees the cabin */
static uint8_t currentFloor(void)
{
    uint8_t ir = PINB;

    if (IR_ACTIVE_LOW)
        ir = ~ir;
    if (ir & (1 << PB0)) return 1;
    if (ir & (1 << PB1)) return 2;
    if (ir & (1 << PB2)) return 3;
    return 0;
}

static uint8_t emergencyPressed(void)
{
    if (PIND & (1 << EMERGENCY))
        return 0;
    _delay_ms(5);
    return !(PIND & (1 << EMERGENCY));
}

/* ================= REQUEST QUEUE ================= */

/* Bit 0 = floor 1, bit 1 = floor 2, bit 2 = floor 3 */
#define REQUEST(floor)  (1 << ((floor) - 1))

static volatile uint8_t requests = 0;
static uint8_t lastFloor = 0;    /* floor where the cabin last stopped, 0 = unknown */

#define TICKS_10MS  ((uint8_t)(F_CPU / 1024 / 100))

/* Reads the buttons about every 10 ms, also while the cabin is moving */
static void queueInit(void)
{
    TCCR0 = (1 << CS02) | (1 << CS00);       /* free running, clock / 1024 */
    OCR0 = TCNT0 + TICKS_10MS;
    TIMSK |= (1 << OCIE0);
    sei();
}

ISR(TIMER0_COMP_vect)
{
    /* Start as "pressed": a button held at power-up must be released first */
    static uint8_t old1 = BTN_MASK, old2 = BTN_MASK, pressed = BTN_MASK;
    uint8_t now = ~PIND & BTN_MASK;
    uint8_t down = now & old1 & old2;        /* 3 equal readings = real press */
    uint8_t held = now | old1 | old2;

    OCR0 += TICKS_10MS;                      /* time of the next reading */

    requests |= down & ~pressed;             /* one press = one request */
    pressed = (pressed | down) & held;
    old2 = old1;
    old1 = now;
}

static void clearRequests(uint8_t mask)
{
    cli();
    requests &= ~mask;
    sei();
}

/*
 * Highest priority = the closest requested floor.
 * Same distance (cabin on 2, floors 1 and 3 requested) = floor 1, go down.
 */
static uint8_t nextFloor(uint8_t from)
{
    uint8_t waiting = requests;
    uint8_t floor, distance;
    uint8_t best = 0, bestDistance = 255;

    for (floor = 1; floor <= 3; floor++)
    {
        if (!(waiting & REQUEST(floor)))
            continue;
        distance = (floor > from) ? floor - from : from - floor;
        if (distance < bestDistance)
        {
            best = floor;
            bestDistance = distance;
        }
    }
    return best;
}

/* ================= MOTOR ================= */

static void stopMotor(void)
{
    TCCR1A &= ~(1 << COM1A1);    /* disconnect PWM so ENA is truly 0 */
    PORTD &= ~(1 << MOTOR_EN);
    PORTC &= ~((1 << MOTOR_IN1) | (1 << MOTOR_IN2));
    ledOff();
}

static void startMotor(uint8_t direction)
{
    uint8_t up = (direction == GOING_UP);

    OCR1A = up ? SPEED_UP : KICK_DOWN;

    if (MOTOR_REVERSE)
        direction = !direction;

    if (direction == GOING_UP)
    {
        PORTC &= ~(1 << MOTOR_IN2);
        PORTC |=  (1 << MOTOR_IN1);
    }
    else
    {
        PORTC &= ~(1 << MOTOR_IN1);
        PORTC |=  (1 << MOTOR_IN2);
    }
    TCCR1A |= (1 << COM1A1);
    ledOn();

    if (!up)
    {
        _delay_ms(KICK_MS);
        OCR1A = SPEED_DOWN;
    }
}

/* ================= EMERGENCY ================= */

static void waitEmergencyRelease(void)
{
    uint8_t quiet = 0;

    while (quiet < 50)           /* released for 50 ms in a row */
    {
        _delay_ms(1);
        if (PIND & (1 << EMERGENCY))
            quiet++;
        else
            quiet = 0;
    }
}

/* Motor stays off until the emergency button is pressed a second time */
static void emergencyStop(void)
{
    uint16_t t = 0;
    uint8_t saved = requests;    /* floor buttons are ignored during emergency */

    stopMotor();
    segRaw(SEG_E);
    ledOn();
    LCD_show("EMERGENCY STOP", "PRESS TO RESUME");
    waitEmergencyRelease();

    while (!emergencyPressed())
    {
        _delay_ms(1);
        if (++t >= 250)
        {
            t = 0;
            uint8_t savedSREG = SREG;
            cli();
            PORTD ^= (1 << LED);
            SREG = savedSREG;
        }
    }

    LCD_show("RESUMING...", "");
    waitEmergencyRelease();
    ledOff();
    requests = saved;
}

/* ================= SERVO DOOR (Timer2) ================= */

#define SERVO_TICKS(us) ((uint16_t)((F_CPU / 1000UL * (us) + 32000UL) / 64000UL))
#define SERVO_CLOSED_TICKS SERVO_TICKS(1000UL)
#define SERVO_OPEN_TICKS   SERVO_TICKS(1500UL)
#define SERVO_FRAME_TICKS  SERVO_TICKS(20000UL)
#define DOOR_TRAVEL_MS 700U

static volatile uint8_t doorOpen = 0;

/* Timer2 runs freely at F_CPU / 64. PD4 is toggled in software.
 * Split long intervals into chunks that fit the 8-bit timer. */
static void servoInit(void)
{
    DDRD |= (1 << SERVO_PIN);
    PORTD &= ~(1 << SERVO_PIN);
    TCCR2 = (1 << CS22);          /* Timer2 prescaler 64 */
    TCNT2 = 0;
    OCR2 = 32;
    TIFR = (1 << OCF2);
    TIMSK |= (1 << OCIE2);
    sei();
}

ISR(TIMER2_COMP_vect)
{
    static uint8_t high = 0;
    static uint16_t remaining = 0;
    static uint16_t pulse = SERVO_CLOSED_TICKS;
    uint8_t chunk;

    if (remaining == 0)
    {
        if (high)
        {
            PORTD &= ~(1 << SERVO_PIN);
            high = 0;
            remaining = SERVO_FRAME_TICKS - pulse;
        }
        else
        {
            pulse = doorOpen ? SERVO_OPEN_TICKS : SERVO_CLOSED_TICKS;
            PORTD |= (1 << SERVO_PIN);
            high = 1;
            remaining = pulse;
        }
    }

    /* Avoid a very short final chunk. */
    chunk = remaining > 200 ? 128 : (uint8_t)remaining;
    remaining -= chunk;
    OCR2 += chunk;
}

static void doorWait(uint16_t ms)
{
    while (ms--)
    {
        _delay_ms(1);
        if (emergencyPressed())
            emergencyStop();
    }
}

static void openDoor(void)
{
    doorOpen = 1;
    doorWait(DOOR_TRAVEL_MS);
}

static void closeDoor(void)
{
    doorOpen = 0;
    doorWait(DOOR_TRAVEL_MS);
}

/* ================= MOVEMENT ================= */

static void showGoing(uint8_t target)
{
    char text[] = "GOING TO FLOOR 1";
    text[15] = '0' + target;
    LCD_show(text, "PLEASE WAIT");
}

/*
 * Runs the motor until the target sensor sees the cabin.
 * target 0 = stop at the first floor found.
 * passing2 = 1: travelling between 1 and 3, also stop at 2 if it is requested.
 * Returns the floor reached, or 0 on failure.
 */
static uint8_t runUntil(uint8_t target, uint8_t direction, uint8_t passing2)
{
    uint16_t ms = 0;
    uint8_t floor;

    lastFloor = 0;               /* unknown until the cabin stops at a floor */
    startMotor(direction);

    while (1)
    {
        floor = currentFloor();
        if (floor)
        {
            segFloor(floor);

            if (floor == target || target == 0 ||
                (passing2 && floor == 2 && (requests & REQUEST(2))))
            {
                stopMotor();
                lastFloor = floor;
                return floor;
            }

            /* Reached the end of the shaft: target sensor was missed */
            if ((direction == GOING_UP && floor == 3) ||
                (direction == GOING_DOWN && floor == 1))
            {
                stopMotor();
                segRaw(SEG_E);
                LCD_show("SENSOR MISSED", "CHECK IR SENSORS");
                return 0;
            }
        }

        if (emergencyPressed())
        {
            emergencyStop();
            if (target)
                showGoing(target);
            segFloor(currentFloor());
            startMotor(direction);
        }

        _delay_ms(1);
        if (++ms >= MOVE_TIMEOUT_MS)
        {
            stopMotor();
            segRaw(SEG_E);
            LCD_show("MOVE TIMEOUT", "MOTOR STOPPED");
            return 0;
        }
    }
}

/* Goes from floor to target. Returns 0 if the trip failed. */
static uint8_t goToFloor(uint8_t target, uint8_t floor)
{
    char text[] = "FLOOR 1 REACHED";
    if (floor != target)
    {
        showGoing(target);
        target = runUntil(target, target > floor ? GOING_UP : GOING_DOWN,
                          floor != 2 && target != 2);
        if (target == 0)
            return 0;
    }
    lastFloor = target;

    segFloor(target);
    text[6] = '0' + target;
    stopMotor();
    LCD_show(text, "DOOR OPENING");
    openDoor();
    LCD_show(text, "DOOR OPEN");
    doorWait(ARRIVED_MS);
    LCD_show(text, "DOOR CLOSING");
    closeDoor();

    segFloor(target);
    clearRequests(REQUEST(target));          /* this floor is served */
    return 1;
}

/* Serves every waiting request, the closest floor first */
static void serveRequests(void)
{
    uint8_t floor;

    while (requests)
    {
        floor = currentFloor();
        if (floor == 0)
            floor = lastFloor;

        /* Between floors: go down until any sensor sees the cabin */
        if (floor == 0)
        {
            LCD_show("FINDING FLOOR...", "PLEASE WAIT");
            floor = runUntil(0, GOING_DOWN, 0);
            if (floor)
                _delay_ms(300);
        }

        if (floor == 0 || !goToFloor(nextFloor(floor), floor))
        {
            clearRequests(BTN_MASK);         /* error: never restart by itself */
            return;
        }
    }
    LCD_show("ELEVATOR READY", "SELECT FLOOR");
}

/* ================= TEST MODE ================= */

/*
 * Line 1: the three IR sensors,  1 = sees the cabin
 * Line 2: the four buttons,      1 = pressed
 * 7-segment: floor seen by the IR sensors
 * Hold button 1 = motor DOWN, hold button 3 = motor UP
 */
static void testMode(void)
{
    char ir[]  = "IR 1:0 2:0 3:0";
    char bt[]  = "B 1:0 2:0 3:0 E0";
    uint8_t a, b, i;

    LCD_show("TEST MODE", "RELEASE BUTTON");
    waitEmergencyRelease();

    while (1)
    {
        b = ~PIND;
        if ((b & BTN_MASK) == (1 << PD0))
            startMotor(GOING_DOWN);
        else if ((b & BTN_MASK) == (1 << PD2))
            startMotor(GOING_UP);
        else
            stopMotor();

        a = IR_ACTIVE_LOW ? ~PINB : PINB;
        for (i = 0; i < 3; i++)
        {
            ir[5 + 4 * i] = (a & (1 << i)) ? '1' : '0';
            bt[4 + 4 * i] = (b & (1 << i)) ? '1' : '0';
        }
        bt[15] = (b & (1 << EMERGENCY)) ? '1' : '0';

        segFloor(currentFloor());
        LCD_show(ir, bt);
        _delay_ms(50);
    }
}

/* ================= MAIN ================= */

int main(void)
{
    uint8_t i, floor, shown;
    uint16_t ms;

    /* Free PC2 / PC3 from JTAG: must be written twice, quickly */
    i = MCUCSR | (1 << JTD);
    MCUCSR = i;
    MCUCSR = i;

    DDRC  |= (1 << MOTOR_IN1) | (1 << MOTOR_IN2);
    DDRD  |= (1 << MOTOR_EN) | (1 << LED);
    DDRA  |= 0x7F;

    DDRB  &= ~IR_MASK;
    PORTB |=  IR_ACTIVE_LOW ? IR_MASK : 0;
    DDRD  &= ~(BTN_MASK | (1 << EMERGENCY));
    PORTD |=   BTN_MASK | (1 << EMERGENCY);

    /* Timer1 8-bit fast PWM, prescaler 8 */
    TCCR1A = (1 << WGM10);
    TCCR1B = (1 << WGM12) | (1 << CS11);
    stopMotor();
    servoInit();
    _delay_ms(DOOR_TRAVEL_MS);
    segFloor(0);

    /* 3 blinks, 1 second each: proves the chip runs and F_CPU is right */
    for (i = 0; i < 3; i++)
    {
        ledOn();
        _delay_ms(500);
        ledOff();
        _delay_ms(500);
    }

    I2C_init();
    LCD_init();

    if (emergencyPressed())
        testMode();

    LCD_show("ELEVATOR READY", "SELECT FLOOR");
    shown = 0;
    segFloor(0);
    queueInit();

    while (1)
    {
        if (emergencyPressed())
        {
            emergencyStop();
            LCD_show("ELEVATOR READY", "SELECT FLOOR");
            shown = 0;
            segFloor(0);
        }

        floor = currentFloor();
        if (floor && floor != shown)
        {
            segFloor(floor);
            shown = floor;
        }

        if (requests)
        {
            /* Give a second button time to join, then pick the closest */
            for (ms = 0; ms < TOGETHER_MS; ms++)
            {
                _delay_ms(1);
                if (emergencyPressed())
                    emergencyStop();
            }
            serveRequests();
            shown = currentFloor();   /* keeps E on the display after an error */
        }
        _delay_ms(5);
    }
}

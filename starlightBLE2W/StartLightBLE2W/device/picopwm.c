// File: picopwm.c

#include "common.h"
#include "picopwm.h"

#include <stdio.h>
#include <math.h>

#include <hardware/clocks.h>
#include <hardware/pwm.h>
#include <pico/stdlib.h>

#include "error.h"
#include "picopins.h"


#define PWM_WRAP        10000u      // Regular PWM: clk_sys / 10001.
#define SERVO_TICK_HZ   1000000u    // 1 us per count.
#define SERVO_WRAP      19999u      // 20000 us period = 50 Hz.
#define SERVO_MIN_US    1000u       // 5% duty, position 0.
#define SERVO_MAX_US    2000u       // 10% duty, position 100.0.

#define GAMMA 2.2


typedef struct 
{
    bool active;
    bool servo;
    bool use_gamma;

    uint32_t pin;
    uint32_t slice_num;
    uint32_t channel;
    uint32_t duty;
    uint32_t bright;

} PICO_PWM;

PRIVATE PICO_PWM pwm_pins[MAX_PWM_PIN] = {0};

PRIVATE PICO_PWM* PicoPWM_Get_Record(uint8_t pin)
{
    if (pin < MAX_PWM_PIN) { return &pwm_pins[pin]; }

    POST_ERROR("Invalid PWM pin %d!", pin);
    return NULL;
}


PRIVATE uint32_t apply_gamma(uint32_t x)
{
    double f = (double)x / (double)MAX_BRIGHT;

    return (uint32_t)(pow(f, GAMMA) * (PWM_WRAP + 1));
}


// High impedance: not driven, no pulls.
PRIVATE void PicoPWM_Tristate(uint8_t pin)
{
    gpio_init(pin);                         // SIO, input.
    gpio_disable_pulls(pin);
    gpio_set_input_enabled(pin, false);     // Avoids RP2350-E9 leakage on a floating pad.
}


// Frequency is per slice, so PWM and servo can't share one.
PRIVATE bool PicoPWM_Slice_Conflict(uint32_t slice_num, uint8_t pin, bool servo)
{
    for (uint32_t i = 0; i < MAX_PWM_PIN; ++i)
    {
        const PICO_PWM* p = &pwm_pins[i];
        if (i != pin && p->active && p->slice_num == slice_num && p->servo != servo) { return true; }
    }
    return false;
}


PRIVATE bool PicoPWM_Configure(uint8_t pin, bool servo, bool use_gamma)
{
    PICO_PWM* pwm = PicoPWM_Get_Record(pin);
    if (!pwm) { return false; }

    uint32_t slice_num = pwm_gpio_to_slice_num(pin);
    if (PicoPWM_Slice_Conflict(slice_num, pin, servo))
    {
        return POST_ERROR("Pin %d: PWM slice %u already used at another frequency!", pin, (unsigned)slice_num);
    }

    *pwm = (PICO_PWM){
        .active = true,
        .servo = servo,
        .use_gamma = use_gamma,
        .pin = pin,
        .slice_num = slice_num,
        .channel = pwm_gpio_to_channel(pin),
        .bright = servo ? PWM_OFF : 0
    };

    float clkdiv = servo ? (float)clock_get_hz(clk_sys) / SERVO_TICK_HZ : 1.0f;

    pwm_set_clkdiv(slice_num, clkdiv);
    pwm_set_wrap(slice_num, servo ? SERVO_WRAP : PWM_WRAP);
    pwm_set_chan_level(slice_num, pwm->channel, 0);     // No output until first write.
    if (servo) { PicoPWM_Tristate(pin); }              // Servos start off.
    else { gpio_set_function(pin, GPIO_FUNC_PWM); }
    pwm_set_enabled(slice_num, true);

    return true;
}


PUBLIC bool PicoPWM_Initialize(uint8_t pin, bool use_gamma)
{
    return PicoPWM_Configure(pin, false, use_gamma);
}


PUBLIC bool PicoPWM_Initialize_Servo(uint8_t pin)
{
    return PicoPWM_Configure(pin, true, false);
}


PUBLIC void PicoPWM_Release(uint8_t pin)
{
    PICO_PWM* pwm = PicoPWM_Get_Record(pin);
    if (!pwm || !pwm->active) { return; }

    pwm_set_chan_level(pwm->slice_num, pwm->channel, 0);
    PicoPWM_Tristate(pin);
    *pwm = (PICO_PWM){0};
}


PUBLIC void PicoPWM_Set_Bright(uint8_t pin, uint32_t bright)
{
    PICO_PWM* pwm = PicoPWM_Get_Record(pin);
    if (!pwm || !pwm->active) { POST_ERROR("PWM pin %d not initialized!", pin); return; }

    if (bright != PWM_OFF && bright > MAX_BRIGHT) { bright = MAX_BRIGHT; }

    pwm->bright = bright;

    if (bright == PWM_OFF)
    {
        pwm->duty = 0;      // Slice keeps running for the other channel.
    }
    else if (pwm->servo)
    {
        pwm->duty = SERVO_MIN_US + (bright * (SERVO_MAX_US - SERVO_MIN_US)) / MAX_BRIGHT;
    }
    else
    {
        pwm->duty = pwm->use_gamma ? apply_gamma(bright)
                                   : (bright * (PWM_WRAP + 1)) / MAX_BRIGHT;
    }

    pwm_set_chan_level(pwm->slice_num, pwm->channel, pwm->duty);

    if (bright == PWM_OFF) { PicoPWM_Tristate(pin); }
    else { gpio_set_function(pin, GPIO_FUNC_PWM); }
}


PUBLIC uint32_t PicoPWM_Get_Bright(uint8_t pin)
{
    PICO_PWM* pwm = PicoPWM_Get_Record(pin);

    return pwm ? pwm->bright : 0;
}


// Endfile: picopwm.c
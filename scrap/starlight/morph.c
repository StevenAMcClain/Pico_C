// File: Morph.c

#include <stdio.h>
#include "Common.h"
#include "Morph.h"

#include "beng.h"
#include "scene.h"

#define ABS(x) ((x < 0) ? -x : x)


PRIVATE uint32_t ticks(FLOAT val, FLOAT tick_time)
//
// Convert time in seconds into tick count.
{
	return (uint32_t)((ABS(val) / tick_time) + 0.5);
}


PRIVATE void calc_morph_step(
	FLOAT trans_time, FLOAT tick_time, 
	LED_VAL starting, LED_VAL ending, 
	MORPH_STEP* step
  )
{
	if (step)
	{
		FLOAT diff = ending - starting;

		int isneg = 1;								// Step direction.

		if (diff < 0)
		{
			isneg = -1;
			diff = -diff;
		}

		if (diff <= 0.00001)			// No difference.
		{
			step->period = 0;
			step->step = 0;
		}
		else
		{
			FLOAT step_time = trans_time / diff;

			if (step_time < tick_time)
			{
				FLOAT steps_per_tick = tick_time / step_time;
				// printf("\tSteps per tick %1.1f\n", steps_per_tick);
				step->period = 1;
				int8_t s = steps_per_tick;
				step->step = s * isneg;
			}
			else
			{
				FLOAT ticks_per_step = step_time / tick_time;	
				// printf("\tTicks per step %1.1f\n", ticks_per_step);
				step->period = ticks_per_step;
				step->step = isneg;
			}
		}

		step->count = step->period;
	}
}


PUBLIC void Morph_Start(LED* leds, LED_MORPH* ledmorph, uint32_t morph_time, uint32_t tick_speed, SCENE_ID scene_id)
{
    FLOAT mt = (FLOAT)morph_time / 1000.0;     // Morph time in seconds.
    FLOAT tick_time = tick_speed / 1E6;			// Tick time in seconds.

    LED* dest = ledmorph->dests;
    LED_MORPH_SINGLE* sing = ledmorph->morphs;

    Render_Scene_Id(dest, ledmorph->num_leds, scene_id);   // Render target scene to destination array.

    for (int i = 0; i < ledmorph->num_leds; ++i)
    {
        calc_morph_step(mt, tick_time, leds->led.red,   dest->led.red,   &sing->red);
		// printf("i %d, mtime %1.1f, start %d, end %d, step: period %d, step %d\n", 
		//  	    i, mt, leds->led.red,   dest->led.red, sing->red.period, sing->red.step);

		calc_morph_step(mt, tick_time, leds->led.blue,  dest->led.blue,  &sing->blue);
		// printf("i %d, mtime %1.1f, start %d, end %d, step: period %d, step %d\n", 
		//  	    i, mt, leds->led.blue,   dest->led.blue, sing->blue.period, sing->blue.step);

		calc_morph_step(mt, tick_time, leds->led.green, dest->led.green, &sing->green);
		// printf("i %d, mtime %1.1f, start %d, end %d, step: period %d, step %d\n", 
		//  	    i, mt, leds->led.green,   dest->led.green, sing->green.period, sing->green.step);

        leds++; dest++; sing++;
    }
}


// typedef struct MorphCase
// {
// 	FLOAT trans_time;			// Transition time in seconds.
// 	LED_VAL starting;			// Starting value.
// 	LED_VAL ending;				// Ending value.

// } MORPHCASE;

// #define TICK_TIME_SECONDS 0.05

// MORPHCASE Cases[] = 
// {
// 	{0.1, 0, 50},
// 	{0.1, 50, 0},
// 	{0.1, 0, 255},
// 	{0.1, 255, 0},

// 	{1.0, 0, 50},
// 	{1.0, 50, 0},
// 	{1.0, 0, 255},
// 	{1.0, 255, 0},

// 	{10.0, 0, 50},
// 	{10.0, 50, 0},
// 	{10.0, 0, 255},
// 	{10.0, 255, 0},

// 	{100.0, 0, 50},
// 	{100.0, 50, 0},
// 	{100.0, 0, 255},
// 	{100.0, 255, 0},
// };

// #define NUM_CASES (sizeof(Cases) / sizeof(MORPHCASE))


// PUBLIC void Morph_Test(void)
// {
// 	int n = 0;
// 	int i = NUM_CASES;
// 	MORPHCASE* mc = Cases;

// 	printf("Morph Test\n");

// 	while (i--)
// 	{
// 		MORPH_STEP mstep;
// 		calc_morph_step(mc->trans_time, TICK_TIME_SECONDS, mc->starting, mc->ending, &mstep);

// 		printf("i %d, mtime %1.1f, start %d, end %d, step: period %d, step %d\n", 
// 			    ++n, mc->trans_time, mc->starting, mc->ending, mstep.period, mstep.step);
// 		++mc;
// 	}
// 	printf("\nDone.\n");
// }

// PRIVATE void dump_led(LED* led, char*str)
// {
//     PRINTF("%s r(%d), g(%d), b(%d)\n", str, led->led.red, led->led.green, led->led.blue);
// }


// PRIVATE void dump_morph(LED_MORPH_SINGLE* morph)
// {
//     PRINTF("\tred. count %u, period %u, step %d\n", morph->counts.red, morph->periods.red, morph->steps.red);
//     PRINTF("\tgreen. count %u, period %u, step %d\n", morph->counts.green, morph->periods.green, morph->steps.green);
//     PRINTF("\tred. count %u, period %u, step %d\n", morph->counts.blue, morph->periods.blue, morph->steps.blue);
// }


PRIVATE LED_VAL add_step(LED_VAL val, int8_t step, LED_VAL dest)
{
	int32_t newval = val + step;
	bool overflow = (step > 0) ? (newval > dest) : (newval < dest);

	return overflow ? dest : newval;
}


#define MORPH_STEP(color, morph, cstring)\
        if (led->led.color != dest_led->led.color)\
		{\
		    if (morph.count && (--morph.count == 0))\
			{\
				morph.count = morph.period;\
				led->led.color = add_step(led->led.color, morph.step, dest_led->led.color);\
				LED_Needs_Update(1 << led->led.phy_num);\
				got_one = true;\
				first = false;\
			}\
		}
			// else { printf("TICK\n"); }\
				// printf("%s start %d, step %d, dest %d\n", cstring, led->led.color, morph.step, dest_led->led.color);\


PUBLIC bool Morph_Step(void* bsv)
{
    BENG_STATE* bs = bsv;
    bool got_one = false;
    LED_MORPH* morph = &bs->morph;
    LEDS_PHY* phy = LED_Get_Phy(bs->phy_idx);

	if (phy)
	{
		LED* led = phy->led_data;
		LED* dest_led = morph->dests;  
		LED_MORPH_SINGLE* msing = morph->morphs;
		int n = phy->led_count;
		bool first = true;

		while (n--)
		{
			MORPH_STEP(red, msing->red, "red");
			MORPH_STEP(blue, msing->blue, "blue");
			MORPH_STEP(green, msing->green, "green");

			++led; ++dest_led; ++msing;
		}

		// if (!first) { PRINTF("\n"); }
	}

    if (got_one)  { LEDS_Do_Update();  }

    return got_one;
}

// EndFile: morph.c

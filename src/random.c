/*
 * random.c
 * Copyright (C) 2009-2025 Joachim de Groot <jdegroot@web.de>
 *
 * NLarn is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * NLarn is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifdef __linux__
# define _XOPEN_SOURCE 700
#endif
#ifdef _WIN32
# define _CRT_RAND_S
#endif

#include <glib.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "random.h"
#include "game.h"

/* The following code is taken from xoshiro128starstar.c,
 * which is to be found on http://vigna.di.unimi.it/xorshift/ */

/*  Written in 2018 by David Blackman and Sebastiano Vigna (vigna@acm.org)

To the extent possible under law, the author has dedicated all copyright
and related and neighboring rights to this software to the public domain
worldwide.

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR
IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE. */

/* This is xoshiro128** 1.1, one of our 32-bit all-purpose, rock-solid
   generators. It has excellent speed, a state size (128 bits) that is
   large enough for mild parallelism, and it passes all tests we are aware
   of.

   Note that version 1.0 had mistakenly s[0] instead of s[1] as state
   word passed to the scrambler.

   For generating just single-precision (i.e., 32-bit) floating-point
   numbers, xoshiro128+ is even faster.

   The state must be seeded so that it is not everywhere zero. */


static inline uint32_t rotl(const uint32_t x, int k) {
    return (x << k) | (x >> (32 - k));
}


static uint32_t s[4];

uint32_t next(void) {
    const uint32_t result = rotl(s[1] * 5, 7) * 9;

    const uint32_t t = s[1] << 9;

    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];

    s[2] ^= t;

    s[3] = rotl(s[3], 11);

    return result;
}

/* end xoshiro128starstar.c excerpt */

static bool seeded = false;

/* initialize RNG */
static void rand_seed()
{
    g_assert(seeded == false);

    /* On Windows, use rand_s to seed out RNG; otherwise use random() */
#ifndef G_OS_WIN32
    srandom(g_get_monotonic_time());
#endif

    for (int i = 0; i < 4; i++)
    {
#ifdef G_OS_WIN32
        rand_s(&s[i]);
#else
        s[i] = random();
#endif
    }

    if (!(s[0] | s[1] | s[2] | s[3]))
        s[0] = 1;

    seeded = true;
}

cJSON* rand_serialize()
{
    g_assert(seeded == true);

    cJSON *state = cJSON_CreateArray();
    for (guint i = 0; i < G_N_ELEMENTS(s); i++)
        cJSON_AddItemToArray(state, cJSON_CreateNumber(s[i]));
    return state;
}

void rand_deserialize(cJSON *r)
{
    if (!cJSON_IsArray(r) || cJSON_GetArraySize(r) != G_N_ELEMENTS(s))
        game_load_abort("the random number state must have four words.");

    for (guint i = 0; i < G_N_ELEMENTS(s); i++)
    {
        const cJSON *word = cJSON_GetArrayItem(r, i);
        if (!cJSON_IsNumber(word) || !isfinite(word->valuedouble)
                || word->valuedouble < G_MININT32 || word->valuedouble > G_MAXUINT32
                || trunc(word->valuedouble) != word->valuedouble)
            game_load_abort("a word in the random number state is invalid.");

        /* Older saves represented these same bits as a signed integer. */
        s[i] = (uint32_t)(int64_t)word->valuedouble;
    }

    if (!(s[0] | s[1] | s[2] | s[3]))
    {
        seeded = false;
        rand_seed();
    }
    seeded = true;
}

guint32 rand_0n(guint32 n)
{
    if (!seeded)
    {
        rand_seed();
    }

    switch (n)
    {
        case 0:
        case 1:
            return 0;
        case UINT32_MAX:
            return next();
        default:
            return next() % n;
    }
}

int divert(int value, int percent)
{
    g_assert(value > 0 && percent > 0);

    int lower = value - (value / percent);
    int upper = value + (value / percent);
    if (lower == upper)
        return value;

    return rand_m_n(lower, upper);
}

void shuffle(int array[], int length, int skip)
{
    for (int i = 0; i < length; i++)
    {
        /* fill the array in order */
        array[i] = i;
    }

    for (int i = skip; i < length - 1; i++)
    {
        /* randomize positions */
        int npos = i + rand_0n(length - i);
        int temp = array[i];
        array[i] = array[npos];
        array[npos] = temp;
    }
}

double levy_random(double c, double mu) {
    if (!isfinite(c) || !isfinite(mu) || c <= 0 || mu <= 0)
        return NAN;

    double u = ((double)rand_0n(UINT32_MAX) + 1) / ((double)UINT32_MAX + 2);
    double v = ((double)rand_0n(UINT32_MAX) + 1) / ((double)UINT32_MAX + 2);

    // Inverse transformation for the Lévy distribution
    double x = c / pow(cos(G_PI * (v - 0.5)), 2) * pow(fabs(sin(G_PI * (u - 0.5))), -2 / mu);

    return x;
}

int levy_element(int max, double c, double mu) {
    // Generate a random number in the Lévy distribution
    double random_value = levy_random(c, mu);

    if (max <= 1 || !isfinite(random_value) || random_value <= 0)
        return 0;

    double index = fmod(log(random_value), max);
    return index > 0 ? (int)index : 0;
}

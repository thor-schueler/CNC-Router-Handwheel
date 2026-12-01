// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _LCARS_FONT_H_
#define _LCARS_FONT_H_

#include <Arduino.h>

/**
 * @brief One glyph of a bitmap font: the character, its width in pixels and its coverage map (w * font height bytes,
 * row by row, 0 = background colour, 255 = full text colour). Used with DISPLAY_Wheel::draw_glyph_string().
 */
struct LcarsGlyph
{
    char ch;
    uint8_t w;
    const uint8_t* alpha;
};

/**
 * @brief A bitmap font: all glyphs have the same height.
 */
struct LcarsFont
{
    uint8_t h;                  // height of every glyph in pixels
    uint8_t gap;                // space between two glyphs in pixels
    uint8_t count;              // number of glyphs
    const LcarsGlyph* glyphs;
};

/** The digits 0-9, the decimal point and the minus sign for the X, Y and Z values: condensed so that -299.000 fits. The digits all have the same width. */
extern const LcarsFont lcars_value;

/** The digits 0-9, the decimal point and the minus sign for the feed. The digits all have the same width. */
extern const LcarsFont lcars_feed;

/** The axis letters X, Y and Z. */
extern const LcarsFont lcars_axis;

/** Printable ASCII (32 to 126), 9 pixels high with a 7 pixel cap height, proportional. For the battery text and the message bars. */
extern const LcarsFont lcars_small;

/** The digits 0-9, the decimal point and the minus sign for the machine position, as high as the axis labels of the background. The digits all have the same width. */
extern const LcarsFont lcars_mpos;

#endif // _LCARS_FONT_H_

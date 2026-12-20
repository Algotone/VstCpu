#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace Palette
{
    inline const juce::Colour background  { 0xff15181d };
    inline const juce::Colour header      { 0xff1b1f25 };
    inline const juce::Colour row         { 0xff232931 };
    inline const juce::Colour rowSelected { 0xff2c3745 };
    inline const juce::Colour trough      { 0xff11141a };
    inline const juce::Colour text        { 0xffe6e9ee };
    inline const juce::Colour dim         { 0xff8b95a4 };
    inline const juce::Colour accent      { 0xff4fc3f7 };
    inline const juce::Colour green       { 0xff5fd068 };
    inline const juce::Colour amber       { 0xffffb74d };
    inline const juce::Colour red         { 0xffef5350 };
}

inline juce::Colour loadColour (float fraction)
{
    if (fraction < 0.5f) return Palette::green;
    if (fraction < 0.8f) return Palette::amber;
    return Palette::red;
}

inline juce::String percent (double value, int decimals = 1)
{
    return juce::String (value, decimals) + " %";
}

inline juce::String loadText (float fraction)
{
    return percent (fraction * 100.0, fraction < 0.1f ? 2 : 1);
}

inline juce::String utf8 (const char* s) { return juce::String (juce::CharPointer_UTF8 (s)); }

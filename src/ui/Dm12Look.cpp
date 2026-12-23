/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Look.h"
#include "BinaryData.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dm12ui {

namespace {

inline uint32_t hash2d(int x, int y) noexcept
{
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

inline float valueNoise(float x, float y) noexcept
{
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);

    auto s = [](int ix, int iy) {
        return static_cast<float>(hash2d(ix, iy) & 0xFFFFu) / 65535.0f;
    };
    const float a = s(x0, y0);
    const float b = s(x0 + 1, y0);
    const float c = s(x0, y0 + 1);
    const float d = s(x0 + 1, y0 + 1);
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy;
}

void renderWoodCheek(juce::Image &img, int x0, int w, bool isRight, suite::UiTheme theme)
{
    const int h = img.getHeight();
    juce::Image::BitmapData bm(img, juce::Image::BitmapData::readWrite);
    for (int y = 0; y < h; ++y) {
        const float ny = static_cast<float>(y) / static_cast<float>(std::max(1, h));
        for (int dx = 0; dx < w; ++dx) {
            const int x = x0 + dx;
            const float u = static_cast<float>(dx) / static_cast<float>(std::max(1, w - 1));
            const float innerDist = isRight ? u : (1.0f - u);

            if (theme == suite::UiTheme::HighContrast) {
                const bool border = (dx == 0 || dx == w - 1 || y == 0 || y == h - 1);
                bm.setPixelColour(x, y, border ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFF141414));
                continue;
            }

            const float warp = valueNoise(static_cast<float>(x) * 0.14f, static_cast<float>(y) * 0.012f) * 2.2f;
            const float rings = std::sin((static_cast<float>(dx) * 0.58f + warp * 2.6f)) * 0.5f + 0.5f;
            const float fineGrain = valueNoise(static_cast<float>(x) * 0.7f, static_cast<float>(y) * 0.055f);
            const float pore = valueNoise(static_cast<float>(x) * 1.6f, static_cast<float>(y) * 0.22f);

            const float grain = rings * 0.52f + fineGrain * 0.34f + pore * 0.14f;

            float shade = 0.72f + 0.34f * std::sin(u * 3.14159265f);
            shade *= (1.08f - 0.22f * ny);
            if (innerDist < 0.14f) {
                shade *= (0.76f + 1.9f * innerDist);
            }
            if (u < 0.08f || u > 0.92f) {
                shade *= 0.72f;
            }

            if (theme == suite::UiTheme::DarkGraphite) {
                const float r = std::clamp((34.0f + grain * 26.0f) * shade, 10.0f, 110.0f);
                const float g = std::clamp((36.0f + grain * 28.0f) * shade, 10.0f, 115.0f);
                const float b = std::clamp((42.0f + grain * 32.0f) * shade, 12.0f, 125.0f);
                bm.setPixelColour(x, y, juce::Colour::fromRGB(
                    static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)));
                continue;
            }

            const float r = std::clamp((78.0f + grain * 66.0f) * shade, 14.0f, 220.0f);
            const float g = std::clamp((22.0f + grain * 23.0f) * shade, 5.0f, 110.0f);
            const float b = std::clamp((17.0f + grain * 15.0f) * shade, 4.0f, 80.0f);

            bm.setPixelColour(x, y, juce::Colour::fromRGB(
                static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)));
        }
    }
}

void renderAnodizedMetal(juce::Image &img, int x0, int y0, int w, int h, suite::UiTheme theme)
{
    juce::Image::BitmapData bm(img, juce::Image::BitmapData::readWrite);
    for (int dy = 0; dy < h; ++dy) {
        const int y = y0 + dy;
        const float ny = static_cast<float>(dy) / static_cast<float>(std::max(1, h - 1));
        const float rowGrain = (static_cast<float>(hash2d(17, y) & 0xFFu) / 255.0f - 0.5f) * 3.8f;
        for (int dx = 0; dx < w; ++dx) {
            const int x = x0 + dx;
            if (theme == suite::UiTheme::HighContrast) {
                const uint8_t lum = (y < 38) ? 18 : ((y < 63) ? 8 : ((y >= 242 && y < 274) ? 14 : 6));
                bm.setPixelColour(x, y, juce::Colour::fromRGB(lum, lum, lum));
                continue;
            }

            const float micro = (static_cast<float>(hash2d(x, y) & 0xFFu) / 255.0f - 0.5f) * 2.4f;
            const float streak = (valueNoise(static_cast<float>(x) * 0.018f, static_cast<float>(y) * 0.45f) - 0.5f) * 4.5f;

            const float themeBias = (theme == suite::UiTheme::DarkGraphite) ? -6.5f : 0.0f;
            float base = 31.0f + themeBias + (1.0f - ny) * 8.0f;
            if (y < 38) {
                const float browT = static_cast<float>(y) / 38.0f;
                base = 44.0f + themeBias - browT * 10.0f + std::sin(browT * 3.14159f) * 6.0f;
            } else if (y < 63) {
                base = 24.5f + themeBias;
            } else if (y >= 242 && y < 274) {
                const float lipT = static_cast<float>(y - 242) / 32.0f;
                base = 25.0f + themeBias + lipT * 11.0f;
            } else if (y >= 274) {
                base = 34.0f + themeBias - (static_cast<float>(y - 274) / static_cast<float>(std::max(1, h - 274))) * 9.0f;
            }

            const float lum = std::clamp(base + rowGrain + streak + micro, 8.0f, 92.0f);
            const uint8_t cr = static_cast<uint8_t>(lum);
            const uint8_t cg = static_cast<uint8_t>(std::min(255.0f, lum + 1.0f));
            const uint8_t cb = static_cast<uint8_t>(std::min(255.0f, lum + (theme == suite::UiTheme::DarkGraphite ? 4.0f : 3.0f)));
            bm.setPixelColour(x, y, juce::Colour::fromRGB(cr, cg, cb));
        }
    }
}

void drawOpenAmEmblem(juce::Graphics &g, juce::Rectangle<float> area)
{
    const float cx = area.getCentreX();
    const float cy = area.getY() + 26.0f;

    // Clean crisp geometric soundwave / triangle emblem inspired by hardware left badge
    juce::Path p;
    p.addRoundedRectangle(cx - 17.0f, cy - 14.0f, 34.0f, 28.0f, 6.0f);
    g.setColour(juce::Colour(0xFF9EA5AF).withAlpha(0.75f));
    g.strokePath(p, juce::PathStrokeType(1.4f));

    juce::Path wave;
    wave.startNewSubPath(cx - 11.0f, cy + 4.0f);
    wave.lineTo(cx - 4.0f, cy - 7.0f);
    wave.lineTo(cx + 2.0f, cy + 7.0f);
    wave.lineTo(cx + 9.0f, cy - 4.0f);
    wave.lineTo(cx + 12.0f, cy + 1.0f);
    g.setColour(juce::Colour(0xFFD5DCE4).withAlpha(0.88f));
    g.strokePath(wave, juce::PathStrokeType(1.7f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));

    g.setFont(Fonts::instance().makeSemi(10.5f));
    g.setColour(juce::Colour(0xFFC5CCD4).withAlpha(0.86f));
    g.drawText("OpenAM", area.withTop(cy + 16.0f).withHeight(16.0f), juce::Justification::centred);
}

} // namespace

const Fonts &Fonts::instance()
{
    static Fonts f = [] {
        Fonts res;
        res.display   = juce::Typeface::createSystemTypefaceFor(BinaryData::MichromaRegular_ttf, BinaryData::MichromaRegular_ttfSize);
        res.condensed = juce::Typeface::createSystemTypefaceFor(BinaryData::ArchivoCondensedBold_ttf, BinaryData::ArchivoCondensedBold_ttfSize);
        res.semiCond  = juce::Typeface::createSystemTypefaceFor(BinaryData::ArchivoSemiCondensedBold_ttf, BinaryData::ArchivoSemiCondensedBold_ttfSize);
        res.uiSans    = juce::Typeface::createSystemTypefaceFor(BinaryData::JostSemiBold_ttf, BinaryData::JostSemiBold_ttfSize);
        res.mono      = juce::Typeface::createSystemTypefaceFor(BinaryData::JetBrainsMonoMedium_ttf, BinaryData::JetBrainsMonoMedium_ttfSize);
        return res;
    }();
    return f;
}

juce::Font Fonts::makeDisplay(float size) const { return juce::Font(juce::FontOptions(display).withHeight(size)); }
juce::Font Fonts::makeCond(float size) const    { return juce::Font(juce::FontOptions(condensed).withHeight(size)); }
juce::Font Fonts::makeSemi(float size) const    { return juce::Font(juce::FontOptions(semiCond).withHeight(size)); }
juce::Font Fonts::makeSans(float size) const    { return juce::Font(juce::FontOptions(uiSans).withHeight(size)); }
juce::Font Fonts::makeMono(float size) const    { return juce::Font(juce::FontOptions(mono).withHeight(size)); }

juce::Image buildChassisBackground(suite::UiTheme theme, bool compactMode)
{
    const int panelH = compactMode ? PANEL_H_COMPACT : PANEL_H;
    juce::Image img(juce::Image::ARGB, PANEL_W, panelH, true);

    renderAnodizedMetal(img, 36, 0, PANEL_W - 72, panelH, theme);
    renderWoodCheek(img, 0, 38, false, theme);
    renderWoodCheek(img, PANEL_W - 38, 38, true, theme);

    juce::Graphics g(img);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);

    const bool hc = (theme == suite::UiTheme::HighContrast);
    const juce::Colour legendCol = hc ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFFDCE1E8).withAlpha(0.92f);
    const juce::Colour subLegendCol = hc ? juce::Colour(0xFFEAEAEA) : juce::Colour(0xFFC5CCD6).withAlpha(0.85f);
    const juce::Colour dividerCol = hc ? juce::Colour(0xFFFFFFFF).withAlpha(0.75f) : juce::Colour(0xFF565B63).withAlpha(0.42f);

    if (!hc) {
        juce::ColourGradient leftAo(juce::Colours::black.withAlpha(0.55f), 38.0f, 0.0f,
                                    juce::Colours::transparentBlack, 52.0f, 0.0f, false);
        g.setGradientFill(leftAo);
        g.fillRect(38.0f, 0.0f, 14.0f, static_cast<float>(panelH));

        juce::ColourGradient rightAo(juce::Colours::black.withAlpha(0.55f), static_cast<float>(PANEL_W - 38), 0.0f,
                                     juce::Colours::transparentBlack, static_cast<float>(PANEL_W - 52), 0.0f, false);
        g.setGradientFill(rightAo);
        g.fillRect(static_cast<float>(PANEL_W - 52), 0.0f, 14.0f, static_cast<float>(panelH));
    }

    for (float fy : {92.0f, 226.0f}) {
        g.setColour(hc ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFF1A0A08));
        g.fillRoundedRectangle(0.0f, fy, 4.0f, 12.0f, 1.5f);
        g.fillRoundedRectangle(static_cast<float>(PANEL_W - 4), fy, 4.0f, 12.0f, 1.5f);
    }

    g.setColour(hc ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFF60666F).withAlpha(0.55f));
    g.drawHorizontalLine(0, 38.0f, static_cast<float>(PANEL_W - 38));
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.drawHorizontalLine(37, 38.0f, static_cast<float>(PANEL_W - 38));
    g.setColour(dividerCol);
    g.drawHorizontalLine(38, 38.0f, static_cast<float>(PANEL_W - 38));

    {
        const auto titleRect = juce::Rectangle<float>(480.0f, 3.0f, 640.0f, 32.0f);
        g.setFont(Fonts::instance().makeDisplay(24.5f));
        g.setColour(juce::Colours::black.withAlpha(0.75f));
        g.drawText("OpenAM-DM12", titleRect.translated(0.0f, 1.8f), juce::Justification::centred);

        if (hc) {
            g.setColour(juce::Colour(0xFFFFDD00));
            g.drawText("OpenAM-DM12", titleRect, juce::Justification::centred);
        } else {
            juce::ColourGradient silver(juce::Colour(0xFFFAFBFD), 800.0f, 5.0f,
                                        juce::Colour(0xFF8C96A2), 800.0f, 32.0f, false);
            silver.addColour(0.45, juce::Colour(0xFFDDE3EC));
            g.setGradientFill(silver);
            g.drawText("OpenAM-DM12", titleRect, juce::Justification::centred);
        }
    }

    const float dividers[] = {104.0f, 236.0f, 330.0f, 388.0f, 480.0f, 724.0f, 1040.0f, 1088.0f, 1262.0f, 1310.0f, 1358.0f};
    g.setColour(dividerCol);
    for (float dx : dividers) {
        g.drawVerticalLine(static_cast<int>(dx), 40.0f, 240.0f);
    }
    g.setColour(hc ? juce::Colour(0xFFFFFFFF).withAlpha(0.6f) : juce::Colours::black.withAlpha(0.45f));
    g.drawHorizontalLine(62, 40.0f, static_cast<float>(PANEL_W - 40));
    g.drawHorizontalLine(241, 40.0f, static_cast<float>(PANEL_W - 40));
    g.setColour(dividerCol);
    g.drawHorizontalLine(242, 40.0f, static_cast<float>(PANEL_W - 40));

    g.setFont(Fonts::instance().makeSemi(13.5f));
    g.setColour(legendCol);
    struct SecTitle { float x, w; const char *text; };
    const SecTitle titles[] = {
        {104.0f, 132.0f, "ARP / SEQ"},
        {236.0f,  94.0f, "LFO 1"},
        {388.0f,  92.0f, "LFO 2"},
        {480.0f, 244.0f, "OSC 1 & 2"},
        {1040.0f, 48.0f, "POLY"},
        {1088.0f, 174.0f, "VCF"},
        {1262.0f, 48.0f, "VCA"},
        {1310.0f, 48.0f, "HPF"},
        {1358.0f, 200.0f, "ENVELOPES"},
    };
    for (const auto &st : titles) {
        g.drawText(st.text, juce::Rectangle<float>(st.x, 42.0f, st.w, 18.0f), juce::Justification::centred);
    }

    g.setFont(Fonts::instance().makeCond(9.5f));
    g.setColour(subLegendCol);
    g.drawText("36-VOICE CLEAN-ROOM  |  FX BYPASSED",
               juce::Rectangle<float>(726.0f, 44.0f, 168.0f, 14.0f), juce::Justification::centred);

    g.setFont(Fonts::instance().makeCond(9.5f));
    g.setColour(subLegendCol);
    auto drawSubBracket = [&](float x1, float x2, float y, const char *txt) {
        const float mid = 0.5f * (x1 + x2);
        g.drawHorizontalLine(static_cast<int>(y), x1, mid - 18.0f);
        g.drawHorizontalLine(static_cast<int>(y), mid + 18.0f, x2);
        g.drawText(txt, juce::Rectangle<float>(mid - 18.0f, y - 6.0f, 36.0f, 12.0f), juce::Justification::centred);
    };
    drawSubBracket(488.0f, 558.0f, 69.0f, "OSC 1");
    drawSubBracket(566.0f, 686.0f, 69.0f, "OSC 2");

    drawOpenAmEmblem(g, juce::Rectangle<float>(44.0f, 96.0f, 56.0f, 70.0f));

    g.setFont(Fonts::instance().makeCond(10.0f));
    g.setColour(legendCol);
    g.drawText("OCTAVE", juce::Rectangle<float>(46.0f, 250.0f, 48.0f, 14.0f), juce::Justification::centredLeft);

    const char *octLabels[5] = {"-2", "-1", "0", "1", "2"};
    for (int i = 0; i < 5; ++i) {
        const float lx = 104.0f + static_cast<float>(i) * 23.0f;
        g.setFont(Fonts::instance().makeCond(8.5f));
        g.drawText(octLabels[i], juce::Rectangle<float>(lx - 9.0f, 244.0f, 18.0f, 10.0f), juce::Justification::centred);
    }

    g.setFont(Fonts::instance().makeSemi(10.5f));
    g.setColour(legendCol);
    g.drawText("ANALOG 36-VOICE POLYPHONIC SYNTHESIZER",
               juce::Rectangle<float>(620.0f, 249.0f, 360.0f, 16.0f), juce::Justification::centred);

    g.setFont(Fonts::instance().makeCond(10.0f));
    g.setColour(legendCol);
    g.drawText("VOICES", juce::Rectangle<float>(1210.0f, 250.0f, 44.0f, 14.0f), juce::Justification::centredRight);
    for (int i = 0; i < 12; ++i) {
        const float lx = 1266.0f + static_cast<float>(i) * 21.0f;
        g.setFont(Fonts::instance().makeCond(8.0f));
        g.drawText(juce::String(i + 1), juce::Rectangle<float>(lx - 8.0f, 244.0f, 16.0f, 10.0f), juce::Justification::centred);
    }

    {
        juce::ColourGradient lip(juce::Colour(0xFF101215), 0.0f, 272.0f,
                                 juce::Colour(0xFF060708), 0.0f, 288.0f, false);
        g.setGradientFill(lip);
        g.fillRect(38.0f, 272.0f, static_cast<float>(PANEL_W - 76), 16.0f);
        g.setColour(dividerCol);
        g.drawHorizontalLine(272, 38.0f, static_cast<float>(PANEL_W - 38));
    }

    if (compactMode) {
        // Sleek compact Rack Performance Strip (y = 288..326) + bottom rail (326..336)
        g.setColour(hc ? juce::Colour(0xFF0C0C0C) : juce::Colour(0xFF181B20));
        g.fillRect(38.0f, 288.0f, static_cast<float>(PANEL_W - 76), 38.0f);
        g.setColour(dividerCol);
        g.drawHorizontalLine(288, 38.0f, static_cast<float>(PANEL_W - 38));
        g.drawHorizontalLine(326, 38.0f, static_cast<float>(PANEL_W - 38));
        g.drawVerticalLine(742, 293.0f, 321.0f);

        g.setFont(Fonts::instance().makeCond(9.5f));
        g.setColour(legendCol);
        g.drawText("UNISON", juce::Rectangle<float>(750.0f, 299.0f, 46.0f, 16.0f), juce::Justification::centredLeft);

        g.setColour(subLegendCol);
        g.drawText("RACK STRIP  (CLICK KB IN TOOLBAR TO EXPAND KEYBED)",
                   juce::Rectangle<float>(1184.0f, 298.0f, 360.0f, 18.0f), juce::Justification::centredRight);

        juce::ColourGradient bot(juce::Colour(0xFF1A1C1F), 0.0f, 326.0f,
                                 juce::Colour(0xFF0E1012), 0.0f, 336.0f, false);
        g.setGradientFill(bot);
        g.fillRect(38.0f, 326.0f, static_cast<float>(PANEL_W - 76), 10.0f);
        return img;
    }

    // Left performance bay recessed chassis bevel (x = 40..236, y = 288..604)
    {
        g.setColour(juce::Colour(0xFF0A0B0D));
        g.fillRect(236.0f, 288.0f, 4.0f, 320.0f);
        g.setColour(dividerCol);
        g.drawVerticalLine(235, 288.0f, 604.0f);

        g.setFont(Fonts::instance().makeCond(9.5f));
        g.setColour(subLegendCol);
        drawSubBracket(50.0f, 226.0f, 357.0f, "UNISON");
        g.setColour(dividerCol);
        g.drawHorizontalLine(464, 50.0f, 226.0f);

        juce::Path pitchWedge;
        pitchWedge.startNewSubPath(82.0f, 483.0f);
        pitchWedge.lineTo(86.0f, 483.0f);
        pitchWedge.lineTo(84.5f, 531.0f);
        pitchWedge.lineTo(86.0f, 579.0f);
        pitchWedge.lineTo(82.0f, 579.0f);
        pitchWedge.lineTo(83.5f, 531.0f);
        pitchWedge.closeSubPath();
        g.setColour(subLegendCol);
        g.fillPath(pitchWedge);

        g.setFont(Fonts::instance().makeCond(9.5f));
        g.setColour(legendCol);
        g.drawText("+", juce::Rectangle<float>(76.0f, 467.0f, 16.0f, 11.0f), juce::Justification::centred);
        g.drawText("-", juce::Rectangle<float>(74.0f, 578.0f, 14.0f, 11.0f), juce::Justification::centred);

        juce::Path modWedge;
        modWedge.startNewSubPath(192.0f, 483.0f);
        modWedge.lineTo(197.0f, 483.0f);
        modWedge.lineTo(195.2f, 579.0f);
        modWedge.lineTo(193.8f, 579.0f);
        modWedge.closeSubPath();
        g.setColour(subLegendCol);
        g.fillPath(modWedge);

        g.setFont(Fonts::instance().makeCond(8.5f));
        g.drawText("MAX", juce::Rectangle<float>(186.0f, 467.0f, 24.0f, 11.0f), juce::Justification::centred);
        g.drawText("MIN", juce::Rectangle<float>(186.0f, 578.0f, 24.0f, 11.0f), juce::Justification::centred);

        g.setFont(Fonts::instance().makeCond(10.0f));
        g.drawText("PITCH", juce::Rectangle<float>(82.0f, 590.0f, 48.0f, 12.0f), juce::Justification::centred);
        g.drawText("MOD",   juce::Rectangle<float>(146.0f, 590.0f, 48.0f, 12.0f), juce::Justification::centred);
    }

    {
        juce::ColourGradient bot(juce::Colour(0xFF1A1C1F), 0.0f, 606.0f,
                                 juce::Colour(0xFF0E1012), 0.0f, 620.0f, false);
        g.setGradientFill(bot);
        g.fillRect(38.0f, 606.0f, static_cast<float>(PANEL_W - 76), 14.0f);
        g.setColour(dividerCol);
        g.drawHorizontalLine(606, 38.0f, static_cast<float>(PANEL_W - 38));
    }

    return img;
}

void drawCcBadge(juce::Graphics &g, juce::Rectangle<float> anchorTopRight, int ccNum)
{
    if (ccNum < 0 || ccNum > 127) {
        return;
    }
    const auto pill = juce::Rectangle<float>(anchorTopRight.getRight() - 23.0f, anchorTopRight.getY() - 2.0f, 24.0f, 10.5f);
    g.setColour(juce::Colour(0xFF0E171D).withAlpha(0.92f));
    g.fillRoundedRectangle(pill, 2.5f);
    g.setColour(juce::Colour(0xFF44D482).withAlpha(0.85f));
    g.drawRoundedRectangle(pill, 2.5f, 0.75f);
    g.setFont(Fonts::instance().makeMono(6.8f));
    g.setColour(juce::Colour(0xFFB7FFD5));
    g.drawText("C" + juce::String(ccNum), pill, juce::Justification::centred);
}

void drawCompactWheelBar(juce::Graphics &g, juce::Rectangle<float> bounds,
                         float posMinus1To1, bool isPitchWheel, bool hovered,
                         const juce::String &label)
{
    const auto lblR = bounds.removeFromLeft(40.0f);
    g.setFont(Fonts::instance().makeCond(9.5f));
    g.setColour(juce::Colour(0xFFCDD4DC));
    g.drawText(label, lblR, juce::Justification::centredLeft);

    const auto track = bounds.reduced(0.0f, 4.0f);
    g.setColour(juce::Colour(0xFF07080B));
    g.fillRoundedRectangle(track, 3.0f);
    g.setColour(hovered ? juce::Colour(0xFFFFB84C) : juce::Colour(0xFF424852));
    g.drawRoundedRectangle(track, 3.0f, 0.9f);

    const float clamped = std::clamp(posMinus1To1, -1.0f, 1.0f);
    const float norm = isPitchWheel ? (0.5f + clamped * 0.5f) : std::clamp((clamped + 1.0f) * 0.5f, 0.0f, 1.0f);
    const float fillW = track.getWidth() - 4.0f;
    const float handleX = track.getX() + 2.0f + norm * fillW;

    g.setColour(juce::Colour(0xFFFF962B).withAlpha(0.45f));
    if (isPitchWheel) {
        const float midX = track.getCentreX();
        g.fillRect(std::min(midX, handleX), track.getY() + 2.0f, std::abs(handleX - midX), track.getHeight() - 4.0f);
    } else {
        g.fillRect(track.getX() + 2.0f, track.getY() + 2.0f, std::max(0.0f, handleX - (track.getX() + 2.0f)), track.getHeight() - 4.0f);
    }

    g.setColour(juce::Colour(0xFFFFDF94));
    g.fillRoundedRectangle(handleX - 2.5f, track.getY() + 1.0f, 5.0f, track.getHeight() - 2.0f, 1.5f);
}

void drawHardwareFader(juce::Graphics &g, juce::Rectangle<float> trackArea,
                       float norm01, bool bipolarScale, bool hovered, bool active,
                       bool showLeftNums, bool showRightNums, bool compactTicks)
{
    const float cx = trackArea.getCentreX();
    const float top = trackArea.getY() + 7.0f;
    const float bot = trackArea.getBottom() - 7.0f;
    const float span = std::max(10.0f, bot - top);

    // Hardware tick ladders on EVERY fader (compact lengths on tighter banks like OSC2 / VCF)
    const float innerGap = compactTicks ? 4.2f : 5.0f;
    const float majorLen = compactTicks ? 4.8f : 6.2f;
    const float minorLen = compactTicks ? 2.8f : 3.6f;

    for (int i = 0; i <= 10; ++i) {
        const float ty = top + (static_cast<float>(i) / 10.0f) * span;
        const bool major = (i == 0 || i == 5 || i == 10);
        const float tickLen = major ? majorLen : minorLen;
        g.setColour(major ? juce::Colour(0xFFC2CAD4).withAlpha(0.78f)
                          : juce::Colour(0xFF858D98).withAlpha(0.50f));
        g.drawLine(cx - innerGap - tickLen, ty, cx - innerGap, ty, major ? 1.1f : 0.8f);
        g.drawLine(cx + innerGap, ty, cx + innerGap + tickLen, ty, major ? 1.1f : 0.8f);
    }

    if (showLeftNums || showRightNums) {
        g.setFont(Fonts::instance().makeCond(7.5f));
        g.setColour(juce::Colour(0xFFAEB6C2).withAlpha(0.82f));
        const char *topLbl = bipolarScale ? "+5" : "10";
        const char *midLbl = bipolarScale ? "0"  : "5";
        const char *botLbl = bipolarScale ? "-5" : "0";
        const float numOff = innerGap + majorLen + 1.5f;
        if (showLeftNums) {
            g.drawText(topLbl, juce::Rectangle<float>(cx - numOff - 11.0f, top - 4.5f, 11.0f, 9.0f), juce::Justification::centredRight);
            g.drawText(midLbl, juce::Rectangle<float>(cx - numOff - 11.0f, top + span * 0.5f - 4.5f, 11.0f, 9.0f), juce::Justification::centredRight);
            g.drawText(botLbl, juce::Rectangle<float>(cx - numOff - 11.0f, bot - 4.5f, 11.0f, 9.0f), juce::Justification::centredRight);
        }
        if (showRightNums) {
            g.drawText(topLbl, juce::Rectangle<float>(cx + numOff, top - 4.5f, 11.0f, 9.0f), juce::Justification::centredLeft);
            g.drawText(midLbl, juce::Rectangle<float>(cx + numOff, top + span * 0.5f - 4.5f, 11.0f, 9.0f), juce::Justification::centredLeft);
            g.drawText(botLbl, juce::Rectangle<float>(cx + numOff, bot - 4.5f, 11.0f, 9.0f), juce::Justification::centredLeft);
        }
    }

    // Recessed dark fader track slot
    const auto slotRect = juce::Rectangle<float>(cx - 2.3f, top - 2.0f, 4.6f, span + 4.0f);
    g.setColour(juce::Colour(0xFF060709));
    g.fillRoundedRectangle(slotRect, 2.0f);
    g.setColour(juce::Colour(0xFF434851).withAlpha(0.45f));
    g.drawRoundedRectangle(slotRect, 2.0f, 0.7f);

    // 3D Concave-top matte-black fader cap with bright white center bar
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    const float capCy = bot - clamped * span;
    const float capW = compactTicks ? 19.5f : 21.0f;
    const float capH = 11.5f;
    const auto capRect = juce::Rectangle<float>(cx - capW * 0.5f, capCy - capH * 0.5f, capW, capH);

    // Drop shadow cast downward on the chassis
    g.setColour(juce::Colours::black.withAlpha(0.70f));
    g.fillRoundedRectangle(capRect.translated(0.0f, 2.8f).expanded(0.8f, 0.5f), 2.5f);

    // Cap sculpted vertical gradient (simulates concave saddle top!)
    juce::ColourGradient capGrad(juce::Colour(0xFF424750), cx, capRect.getY(),
                                 juce::Colour(0xFF14161A), cx, capRect.getBottom(), false);
    capGrad.addColour(0.32, juce::Colour(0xFF1B1E23));
    capGrad.addColour(0.50, juce::Colour(0xFF101216));
    capGrad.addColour(0.72, juce::Colour(0xFF2E333B));
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(capRect, 2.2f);

    // Specular edge bevel (brightened slightly on hover/drag)
    g.setColour((active ? juce::Colour(0xFF7BE8FF) : (hovered ? juce::Colour(0xFFA8B0BC) : juce::Colour(0xFF5B616C)))
                    .withAlpha(active ? 0.92f : 0.68f));
    g.drawRoundedRectangle(capRect.reduced(0.4f), 2.0f, 0.85f);

    // Crisp bright white horizontal center indicator line
    g.setColour(active ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFFF0F3F8));
    g.fillRect(capRect.getX() + 2.0f, capCy - 0.95f, capW - 4.0f, 1.9f);
}

void drawBacklitButton(juce::Graphics &g, juce::Rectangle<float> bounds,
                       LedColor color, bool lit, bool pressed, bool hovered,
                       const juce::String &innerGlyph)
{
    juce::Colour litCore, litMid, litRim, dimCore, dimRim, glowCol;
    switch (color) {
        case LedColor::Amber:
            litCore = juce::Colour(0xFFFFF8DF);
            litMid  = juce::Colour(0xFFFFD06E);
            litRim  = juce::Colour(0xFFD9871E);
            dimCore = juce::Colour(0xFF9C7B4C);
            dimRim  = juce::Colour(0xFF5C4527);
            glowCol = juce::Colour(0xFFFFB840);
            break;
        case LedColor::Cyan:
            litCore = juce::Colour(0xFFEDFFFF);
            litMid  = juce::Colour(0xFF7DF2FF);
            litRim  = juce::Colour(0xFF28B5CF);
            dimCore = juce::Colour(0xFF5D9BA6);
            dimRim  = juce::Colour(0xFF335B63);
            glowCol = juce::Colour(0xFF5CEBFF);
            break;
        case LedColor::White:
        default:
            litCore = juce::Colour(0xFFFFFFFF);
            litMid  = juce::Colour(0xFFEAF2FC);
            litRim  = juce::Colour(0xFFA2B5CA);
            dimCore = juce::Colour(0xFF8C949E);
            dimRim  = juce::Colour(0xFF525861);
            glowCol = juce::Colour(0xFFDCEBFF);
            break;
    }

    // Recessed bezel pocket around silicone switch
    const auto pocket = bounds.expanded(1.4f);
    g.setColour(juce::Colour(0xFF0A0B0D));
    g.fillRoundedRectangle(pocket, 4.0f);

    // Soft ambient panel backlight even when idle + intense bloom when lit
    if (lit) {
        g.setColour(glowCol.withAlpha(0.28f));
        g.fillRoundedRectangle(bounds.expanded(4.0f), 6.2f);
        g.setColour(glowCol.withAlpha(0.15f));
        g.fillRoundedRectangle(bounds.expanded(6.5f), 8.5f);
    } else {
        g.setColour(glowCol.withAlpha(hovered ? 0.14f : 0.06f));
        g.fillRoundedRectangle(bounds.expanded(2.0f), 5.0f);
    }

    const auto btn = pressed ? bounds.reduced(0.6f).translated(0.0f, 0.7f) : bounds;
    if (lit) {
        juce::ColourGradient grad(litCore, btn.getCentreX(), btn.getCentreY(),
                                  litRim, btn.getX(), btn.getBottom(), true);
        grad.addColour(0.55, litMid);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(btn, 3.2f);
        g.setColour(litCore.withAlpha(0.92f));
        g.drawRoundedRectangle(btn.reduced(0.4f), 3.0f, 0.85f);
    } else {
        // Authentic DeepMind 12 dim-backlit translucent silicone keycap
        juce::ColourGradient grad(dimCore.brighter(hovered ? 0.22f : 0.05f), btn.getCentreX(), btn.getCentreY(),
                                  dimRim, btn.getX(), btn.getBottom(), true);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(btn, 3.2f);
        g.setColour(dimCore.brighter(0.25f).withAlpha(hovered ? 0.85f : 0.55f));
        g.drawRoundedRectangle(btn.reduced(0.4f), 3.0f, 0.8f);
    }

    if (innerGlyph.isNotEmpty()) {
        g.setFont(Fonts::instance().makeCond(9.0f));
        g.setColour(lit ? juce::Colour(0xFF1A1E24) : juce::Colour(0xFFD5DCE4).withAlpha(0.85f));
        g.drawText(innerGlyph, btn, juce::Justification::centred);
    }
}

void drawSmallAmberLed(juce::Graphics &g, juce::Point<float> center,
                       float radius, float intensity, int tier)
{
    const float lvl = std::clamp(intensity, 0.0f, 1.0f);
    // Dark metal collar
    g.setColour(juce::Colour(0xFF0A0B0D));
    g.fillEllipse(center.x - radius - 1.2f, center.y - radius - 1.2f,
                  (radius + 1.2f) * 2.0f, (radius + 1.2f) * 2.0f);

    if (lvl > 0.02f) {
        const juce::Colour bloom = (tier >= 2) ? juce::Colour(0xFFFFF0B8)
                                 : (tier == 1) ? juce::Colour(0xFFFFC94D)
                                               : juce::Colour(0xFFFF981A);
        g.setColour(bloom.withAlpha(0.32f * lvl));
        g.fillEllipse(center.x - radius * 2.4f, center.y - radius * 2.4f, radius * 4.8f, radius * 4.8f);

        juce::ColourGradient ledGrad(juce::Colour(0xFFFFFCE2), center.x - radius * 0.25f, center.y - radius * 0.25f,
                                     bloom, center.x + radius, center.y + radius, true);
        g.setGradientFill(ledGrad);
        g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);
        return;
    }

    // Unlit recessed amber jewel
    g.setColour(juce::Colour(0xFF3B2814));
    g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);
    g.setColour(juce::Colour(0xFF6B4E2D).withAlpha(0.45f));
    g.fillEllipse(center.x - radius * 0.55f, center.y - radius * 0.55f, radius * 0.7f, radius * 0.7f);
}

void drawRotaryDial(juce::Graphics &g, juce::Point<float> center, float radius,
                    float angleRad, bool hovered)
{
    // Glowing white halo ring around machined encoder (exact DeepMind 12 signature!)
    g.setColour(juce::Colour(0xFFE0EEFF).withAlpha(hovered ? 0.40f : 0.24f));
    g.fillEllipse(center.x - radius - 5.5f, center.y - radius - 5.5f, (radius + 5.5f) * 2.0f, (radius + 5.5f) * 2.0f);

    g.setColour(juce::Colour(0xFF0A0C0E));
    g.fillEllipse(center.x - radius - 2.5f, center.y - radius - 2.5f, (radius + 2.5f) * 2.0f, (radius + 2.5f) * 2.0f);

    // Bright machined silver chamfer ring
    juce::ColourGradient ringGrad(juce::Colour(0xFFF3F6FA), center.x - radius, center.y - radius,
                                  juce::Colour(0xFF646C76), center.x + radius, center.y + radius, false);
    g.setGradientFill(ringGrad);
    g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);

    // Dark matte brushed aluminum face
    const float innerR = radius * 0.80f;
    juce::ColourGradient faceGrad(juce::Colour(0xFF2B2F35), center.x - innerR, center.y - innerR,
                                  juce::Colour(0xFF14171B), center.x + innerR, center.y + innerR, false);
    g.setGradientFill(faceGrad);
    g.fillEllipse(center.x - innerR, center.y - innerR, innerR * 2.0f, innerR * 2.0f);

    // Subtle tactile thumb dimple orbiting with rotation
    const float dimpleDist = innerR * 0.56f;
    const float dx = center.x + std::cos(angleRad) * dimpleDist;
    const float dy = center.y + std::sin(angleRad) * dimpleDist;
    g.setColour(juce::Colour(0xFF0D0F12));
    g.fillEllipse(dx - 3.6f, dy - 3.6f, 7.2f, 7.2f);
    g.setColour(juce::Colour(0xFF6E7682).withAlpha(0.55f));
    g.drawEllipse(dx - 3.6f, dy - 3.6f, 7.2f, 7.2f, 0.8f);
}

void drawPerformanceKnob(juce::Graphics &g, juce::Point<float> center, float radius,
                         float norm01, bool hovered, const juce::String &label,
                         const char *minLabel, const char *maxLabel)
{
    const float startAng = -2.356194f; // -135 deg from 12 o'clock
    const float endAng = +2.356194f;   // +135 deg
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    const float ang = startAng + clamped * (endAng - startAng);
    const bool compact = radius <= 12.2f && label.isEmpty();

    // 11 radial dial ticks around knob (0..10)
    const float tickIn = compact ? 2.4f : (radius < 15.0f ? 3.2f : 4.0f);
    const float tickMaj = compact ? 5.2f : (radius < 15.0f ? 6.8f : 8.5f);
    const float tickMin = compact ? 3.8f : (radius < 15.0f ? 4.8f : 6.2f);
    for (int i = 0; i <= 10; ++i) {
        const float a = startAng + (static_cast<float>(i) / 10.0f) * (endAng - startAng) - 1.570796f;
        const bool major = (i == 0 || i == 5 || i == 10);
        const float r1 = radius + tickIn;
        const float r2 = radius + (major ? tickMaj : tickMin);
        g.setColour(juce::Colour(0xFFB5BDC8).withAlpha(major ? 0.85f : 0.45f));
        g.drawLine(center.x + std::cos(a) * r1, center.y + std::sin(a) * r1,
                   center.x + std::cos(a) * r2, center.y + std::sin(a) * r2, major ? 1.2f : 0.8f);
    }

    if (minLabel != nullptr && minLabel[0] != '\0') {
        g.setFont(Fonts::instance().makeCond(radius < 15.0f ? 7.2f : 8.0f));
        g.setColour(juce::Colour(0xFFAEB6C2).withAlpha(0.84f));
        g.drawText(minLabel, juce::Rectangle<float>(center.x - radius - 12.0f, center.y + radius * 0.76f, 14.0f, 9.5f), juce::Justification::centred);
    }
    if (maxLabel != nullptr && maxLabel[0] != '\0') {
        g.setFont(Fonts::instance().makeCond(radius < 15.0f ? 7.2f : 8.0f));
        g.setColour(juce::Colour(0xFFAEB6C2).withAlpha(0.84f));
        g.drawText(maxLabel, juce::Rectangle<float>(center.x + radius - 2.0f, center.y + radius * 0.76f, 16.0f, 9.5f), juce::Justification::centred);
    }

    // Drop shadow
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillEllipse(center.x - radius + 1.0f, center.y - radius + 3.5f, radius * 2.0f, radius * 2.0f);

    // Knurled dark skirt
    g.setColour(juce::Colour(0xFF1A1D22));
    g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);
    g.setColour(juce::Colour(0xFF3E444E).withAlpha(0.65f));
    for (int k = 0; k < 18; ++k) {
        const float ka = static_cast<float>(k) * (6.283185f / 18.0f) + ang;
        g.drawLine(center.x + std::cos(ka) * (radius * 0.78f), center.y + std::sin(ka) * (radius * 0.78f),
                   center.x + std::cos(ka) * (radius * 0.98f), center.y + std::sin(ka) * (radius * 0.98f), 1.0f);
    }

    // Machined brushed-silver top cap (matching DeepMind 12 VOLUME / PORTAMENTO knobs!)
    const float capR = radius * 0.72f;
    juce::ColourGradient silverCap(juce::Colour(0xFFF4F7FB), center.x - capR, center.y - capR,
                                   juce::Colour(0xFF7D8590), center.x + capR, center.y + capR, false);
    g.setGradientFill(silverCap);
    g.fillEllipse(center.x - capR, center.y - capR, capR * 2.0f, capR * 2.0f);
    g.setColour(hovered ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFFD0D6DE));
    g.drawEllipse(center.x - capR, center.y - capR, capR * 2.0f, capR * 2.0f, 0.9f);

    // Dark crisp pointer notch on silver cap
    const float pa = ang - 1.570796f;
    g.setColour(juce::Colour(0xFF111317));
    g.drawLine(center.x + std::cos(pa) * (capR * 0.25f), center.y + std::sin(pa) * (capR * 0.25f),
               center.x + std::cos(pa) * (capR * 0.94f), center.y + std::sin(pa) * (capR * 0.94f), 2.2f);

    // Label below knob
    if (label.isNotEmpty()) {
        g.setFont(Fonts::instance().makeCond(radius < 15.0f ? 8.5f : 9.0f));
        g.setColour(juce::Colour(0xFFCDD4DC).withAlpha(0.90f));
        const float labelTop = center.y + radius + (radius < 13.0f ? 8.5f : 8.0f);
        g.drawText(label, juce::Rectangle<float>(center.x - 30.0f, labelTop, 60.0f, 11.0f),
                   juce::Justification::centred);
    }
}

void drawModPitchWheel(juce::Graphics &g, juce::Rectangle<float> bounds,
                       float posMinus1To1, bool isPitchWheel, bool hovered)
{
    // Deep recessed slot
    const auto well = bounds.expanded(3.0f, 3.0f);
    g.setColour(juce::Colour(0xFF050608));
    g.fillRoundedRectangle(well, 4.0f);
    g.setColour(juce::Colour(0xFF3E434B).withAlpha(0.55f));
    g.drawRoundedRectangle(well, 4.0f, 1.0f);

    // Warm translucent orange/amber internal edge glow (visible in DeepMind 12 studio photos!)
    const float glowAlpha = hovered ? 0.52f : 0.34f;
    juce::ColourGradient edgeGlow(juce::Colour(0xFFFF7A18).withAlpha(glowAlpha), bounds.getX(), bounds.getCentreY(),
                                  juce::Colour(0xFFFF962B).withAlpha(glowAlpha * 0.85f), bounds.getRight(), bounds.getCentreY(), false);
    edgeGlow.addColour(0.25, juce::Colour(0xFF231308).withAlpha(0.85f));
    edgeGlow.addColour(0.75, juce::Colour(0xFF231308).withAlpha(0.85f));
    g.setGradientFill(edgeGlow);
    g.fillRoundedRectangle(bounds, 2.5f);

    // Ribbed cylindrical wheel body
    const auto body = bounds.reduced(2.5f, 1.5f);
    juce::ColourGradient cylGrad(juce::Colour(0xFF14161A), body.getCentreX(), body.getY(),
                                 juce::Colour(0xFF0E1013), body.getCentreX(), body.getBottom(), false);
    cylGrad.addColour(0.45, juce::Colour(0xFF343840));
    cylGrad.addColour(0.55, juce::Colour(0xFF282C33));
    g.setGradientFill(cylGrad);
    g.fillRoundedRectangle(body, 2.0f);

    // Horizontal ribbed grip grooves scrolling with wheel position
    const float clamped = std::clamp(posMinus1To1, -1.0f, 1.0f);
    const float scrollOffset = -clamped * 28.0f;
    g.saveState();
    g.reduceClipRegion(body.toNearestInt());
    for (float ry = body.getY() - 32.0f; ry < body.getBottom() + 32.0f; ry += 5.5f) {
        const float y = ry + std::fmod(scrollOffset, 5.5f);
        const float normY = (y - body.getCentreY()) / (body.getHeight() * 0.5f);
        const float vis = std::max(0.0f, 1.0f - normY * normY * 0.75f);
        g.setColour(juce::Colours::black.withAlpha(0.55f * vis));
        g.drawHorizontalLine(static_cast<int>(y), body.getX(), body.getRight());
        g.setColour(juce::Colour(0xFF6B727E).withAlpha(0.32f * vis));
        g.drawHorizontalLine(static_cast<int>(y + 1.0f), body.getX(), body.getRight());
    }

    // Center indicator bar (bright warm amber/white notch moving with wheel!)
    const float normPos = isPitchWheel ? (0.5f - clamped * 0.36f) : (0.86f - (clamped * 0.5f + 0.5f) * 0.72f);
    const float barY = body.getY() + normPos * body.getHeight();
    g.setColour(juce::Colour(0xFFFFC168).withAlpha(0.95f));
    g.fillRoundedRectangle(body.getX() + 1.0f, barY - 2.2f, body.getWidth() - 2.0f, 4.4f, 1.2f);
    g.setColour(juce::Colour(0xFFFFF4DA));
    g.fillRect(body.getX() + 2.5f, barY - 0.8f, body.getWidth() - 5.0f, 1.6f);
    g.restoreState();
}

void drawLfoShapeGlyph(juce::Graphics &g, juce::Rectangle<float> b, int shapeIdx, juce::Colour colour)
{
    g.setColour(colour);
    const float x = b.getX() + 2.0f;
    const float w = b.getWidth() - 4.0f;
    const float cy = b.getCentreY();
    const float amp = b.getHeight() * 0.36f;

    if (shapeIdx == 5 || shapeIdx == 6) {
        g.setFont(Fonts::instance().makeCond(8.5f));
        g.drawText(shapeIdx == 5 ? "S&H" : "S&G", b, juce::Justification::centred);
        return;
    }

    juce::Path p;
    switch (shapeIdx) {
        case 0: // Sine
            p.startNewSubPath(x, cy);
            for (int i = 1; i <= 16; ++i) {
                const float t = static_cast<float>(i) / 16.0f;
                p.lineTo(x + t * w, cy - std::sin(t * 6.283185f) * amp);
            }
            break;
        case 1: // Triangle
            p.startNewSubPath(x, cy);
            p.lineTo(x + w * 0.25f, cy - amp);
            p.lineTo(x + w * 0.75f, cy + amp);
            p.lineTo(x + w, cy);
            break;
        case 2: // Square
            p.startNewSubPath(x, cy + amp);
            p.lineTo(x, cy - amp);
            p.lineTo(x + w * 0.5f, cy - amp);
            p.lineTo(x + w * 0.5f, cy + amp);
            p.lineTo(x + w, cy + amp);
            p.lineTo(x + w, cy);
            break;
        case 3: // Ramp Up
            p.startNewSubPath(x, cy + amp);
            p.lineTo(x + w * 0.85f, cy - amp);
            p.lineTo(x + w * 0.85f, cy + amp);
            break;
        case 4: // Ramp Down
            p.startNewSubPath(x + w * 0.15f, cy + amp);
            p.lineTo(x + w * 0.15f, cy - amp);
            p.lineTo(x + w, cy + amp);
            break;
        default: break;
    }
    g.strokePath(p, juce::PathStrokeType(1.3f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
}

void drawEnvCurveGlyphs(juce::Graphics &g, juce::Rectangle<float> bounds, bool cyanHighlight)
{
    const juce::Colour col = cyanHighlight ? juce::Colour(0xFF7CF2FF) : juce::Colour(0xFFB5BDC8).withAlpha(0.75f);
    g.setColour(col);

    const float x = bounds.getX() + 2.0f;
    const float w = bounds.getWidth() - 4.0f;
    const float rowH = bounds.getHeight() / 3.0f;

    // 1. Top: Convex (fast-attack / arched)
    {
        const float y0 = bounds.getY() + rowH * 0.78f;
        const float y1 = bounds.getY() + rowH * 0.22f;
        juce::Path p;
        p.startNewSubPath(x, y0);
        p.quadraticTo(x + w * 0.18f, y1, x + w * 0.5f, y1);
        p.quadraticTo(x + w * 0.82f, y1, x + w, y0);
        g.strokePath(p, juce::PathStrokeType(1.3f));
    }
    // 2. Middle: Linear (triangle peak)
    {
        const float y0 = bounds.getY() + rowH * 1.78f;
        const float y1 = bounds.getY() + rowH * 1.22f;
        juce::Path p;
        p.startNewSubPath(x, y0);
        p.lineTo(x + w * 0.5f, y1);
        p.lineTo(x + w, y0);
        g.strokePath(p, juce::PathStrokeType(1.3f));
    }
    // 3. Bottom: Concave (exponential scoop)
    {
        const float y0 = bounds.getY() + rowH * 2.78f;
        const float y1 = bounds.getY() + rowH * 2.22f;
        juce::Path p;
        p.startNewSubPath(x, y0);
        p.quadraticTo(x + w * 0.42f, y0, x + w * 0.5f, y1);
        p.quadraticTo(x + w * 0.58f, y0, x + w, y0);
        g.strokePath(p, juce::PathStrokeType(1.3f));
    }
}

void drawOscWaveGlyph(juce::Graphics &g, juce::Rectangle<float> b, bool isPulse, juce::Colour col)
{
    g.setColour(col);
    const float x = b.getX() + 2.0f;
    const float w = b.getWidth() - 4.0f;
    const float yTop = b.getY() + 2.0f;
    const float yBot = b.getBottom() - 2.0f;

    juce::Path p;
    if (!isPulse) {
        p.startNewSubPath(x, yBot);
        p.lineTo(x + w, yTop);
        p.lineTo(x + w, yBot);
    } else {
        p.startNewSubPath(x, yBot);
        p.lineTo(x, yTop);
        p.lineTo(x + w * 0.55f, yTop);
        p.lineTo(x + w * 0.55f, yBot);
        p.lineTo(x + w, yBot);
    }
    g.strokePath(p, juce::PathStrokeType(1.35f));
}

const std::vector<KeyInfo> &getKeybedLayout()
{
    static const std::vector<KeyInfo> keys = [] {
        std::vector<KeyInfo> out;
        // 49 keys: C2 (MIDI 36) to C6 (MIDI 84) -> 29 white keys, 20 black keys
        constexpr float kBedX = 242.0f;
        constexpr float kBedY = 290.0f;
        constexpr float kBedW = 1316.0f;
        constexpr float kWhiteH = 314.0f;
        constexpr float kBlackH = 194.0f;
        constexpr int kNumWhites = 29;
        const float whiteW = kBedW / static_cast<float>(kNumWhites);
        const float blackW = whiteW * 0.61f;

        auto isBlackPc = [](int pc) {
            return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
        };

        // Pass 1: white keys
        int whiteIdx = 0;
        std::array<float, 128> whiteRightX{};
        for (int midi = 36; midi <= 84; ++midi) {
            const int pc = midi % 12;
            if (!isBlackPc(pc)) {
                const float wx = kBedX + static_cast<float>(whiteIdx) * whiteW;
                out.push_back({midi, false, juce::Rectangle<float>(wx, kBedY, whiteW, kWhiteH)});
                whiteRightX[static_cast<size_t>(midi)] = wx + whiteW;
                ++whiteIdx;
            }
        }

        // Pass 2: black keys (with realistic piano offset asymmetry for C#/D# and F#/G#/A#)
        for (int midi = 36; midi <= 84; ++midi) {
            const int pc = midi % 12;
            if (isBlackPc(pc)) {
                const float seam = whiteRightX[static_cast<size_t>(midi - 1)];
                float bias = 0.0f;
                if (pc == 1) bias = -0.10f * blackW;
                else if (pc == 3) bias = +0.10f * blackW;
                else if (pc == 6) bias = -0.12f * blackW;
                else if (pc == 10) bias = +0.12f * blackW;
                const float bx = seam - blackW * 0.5f + bias;
                out.push_back({midi, true, juce::Rectangle<float>(bx, kBedY, blackW, kBlackH)});
            }
        }
        return out;
    }();
    return keys;
}

int hitTestKeybed(juce::Point<float> pos, float *velOut)
{
    const auto &keys = getKeybedLayout();
    // Black keys take priority over overlapping white keys
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
        if (it->bounds.contains(pos)) {
            if (velOut) {
                const float yNorm = (pos.y - it->bounds.getY()) / std::max(1.0f, it->bounds.getHeight());
                *velOut = std::clamp(0.32f + yNorm * 0.68f, 0.25f, 1.0f);
            }
            return it->midiNote;
        }
    }
    return -1;
}

void drawKeybed(juce::Graphics &g, const std::array<bool, 128> &pressedKeys, int hoveredMidiNote)
{
    const auto &keys = getKeybedLayout();

    // Keybed recessed dark bed
    g.setColour(juce::Colour(0xFF060708));
    g.fillRect(240.0f, 288.0f, 1320.0f, 318.0f);

    // Deep crimson keybed felt strip right under the upper deck overhang
    g.setColour(juce::Colour(0xFF7C1418));
    g.fillRect(242.0f, 288.0f, 1316.0f, 5.0f);
    g.setColour(juce::Colour(0xFF42090C));
    g.fillRect(242.0f, 288.0f, 1316.0f, 2.0f);

    // 1. Draw all white keys
    for (const auto &k : keys) {
        if (k.isBlack) continue;
        const bool down = pressedKeys[static_cast<size_t>(k.midiNote)];
        const bool hov = (hoveredMidiNote == k.midiNote);
        const auto r = k.bounds.reduced(0.65f, 0.0f).withTrimmedTop(2.0f);

        juce::Colour topCol = down ? juce::Colour(0xFFD5DCE6) : (hov ? juce::Colour(0xFFFFFFFF) : juce::Colour(0xFFF3F4F6));
        juce::Colour botCol = down ? juce::Colour(0xFFC2CAD6) : juce::Colour(0xFFFBFCFE);
        juce::ColourGradient keyGrad(topCol, r.getCentreX(), r.getY(),
                                     botCol, r.getCentreX(), r.getBottom() - 12.0f, false);
        keyGrad.addColour(0.08, down ? juce::Colour(0xFFE0E6EE) : juce::Colour(0xFFFDFEFE));
        g.setGradientFill(keyGrad);
        g.fillRoundedRectangle(r, 2.5f);

        // Front lip shadow (shows physical key thickness & travel when pressed)
        const float lipH = down ? 4.0f : 9.0f;
        juce::ColourGradient lipGrad(juce::Colour(0xFFD9DEE4), r.getCentreX(), r.getBottom() - lipH,
                                     juce::Colour(0xFFB4BAC2), r.getCentreX(), r.getBottom(), false);
        g.setGradientFill(lipGrad);
        g.fillRect(r.getX() + 0.5f, r.getBottom() - lipH, r.getWidth() - 1.0f, lipH);

        // Subtle cyan-tinted accent along front edge when note is active
        if (down) {
            g.setColour(juce::Colour(0xFF45D8FF).withAlpha(0.55f));
            g.fillRect(r.getX() + 2.0f, r.getBottom() - lipH - 2.0f, r.getWidth() - 4.0f, 2.5f);
        }

        // Crisp hairline key separation
        g.setColour(juce::Colour(0xFF1A1D21).withAlpha(0.75f));
        g.drawRoundedRectangle(r, 2.2f, 0.8f);

        // Subtle octave reference markers on C2..C6 (matching OpenAM-01 usability)
        if ((k.midiNote % 12) == 0) {
            const int octNum = (k.midiNote / 12) - 1;
            g.setFont(Fonts::instance().makeCond(9.0f));
            g.setColour(juce::Colour(0xFF4C5562).withAlpha(down ? 0.82f : 0.56f));
            g.drawText("C" + juce::String(octNum),
                       juce::Rectangle<float>(r.getX(), r.getBottom() - lipH - 17.0f, r.getWidth(), 12.0f),
                       juce::Justification::centred);
        }
    }

    // Soft cast shadow from upper panel overhang across the top of all white keys
    {
        juce::ColourGradient topShadow(juce::Colours::black.withAlpha(0.46f), 0.0f, 291.0f,
                                       juce::Colours::transparentBlack, 0.0f, 314.0f, false);
        g.setGradientFill(topShadow);
        g.fillRect(242.0f, 291.0f, 1316.0f, 23.0f);
    }

    // 2. Draw all sculpted beveled black keys (with drop shadow onto white keys)
    for (const auto &k : keys) {
        if (!k.isBlack) continue;
        const bool down = pressedKeys[static_cast<size_t>(k.midiNote)];
        const bool hov = (hoveredMidiNote == k.midiNote);
        const auto r = k.bounds.withTrimmedTop(1.0f);

        // Soft drop shadow cast right & downward onto white keys
        g.setColour(juce::Colours::black.withAlpha(down ? 0.24f : 0.44f));
        g.fillRoundedRectangle(r.translated(down ? 1.5f : 3.2f, down ? 2.0f : 5.5f), 2.5f);

        // Outer beveled key body
        juce::ColourGradient outer(juce::Colour(0xFF2B2E33), r.getX(), r.getY(),
                                   juce::Colour(0xFF0A0B0E), r.getRight(), r.getBottom(), false);
        g.setGradientFill(outer);
        g.fillRoundedRectangle(r, 2.5f);

        // Raised flat top key facet with specular reflection + chamfered satin front bevel
        const auto topFace = r.reduced(3.4f, 0.0f).withTrimmedTop(2.0f).withTrimmedBottom(down ? 9.0f : 16.0f);
        juce::ColourGradient face(down ? juce::Colour(0xFF2C3440) : (hov ? juce::Colour(0xFF474D57) : juce::Colour(0xFF383D45)),
                                  topFace.getCentreX(), topFace.getY(),
                                  down ? juce::Colour(0xFF181D24) : juce::Colour(0xFF1A1D22),
                                  topFace.getCentreX(), topFace.getBottom(), false);
        g.setGradientFill(face);
        g.fillRoundedRectangle(topFace, 1.5f);

        // Angled front bevel highlight (signature studio reflection on DeepMind 12 sharps/flats)
        const auto bevel = juce::Rectangle<float>(topFace.getX(), topFace.getBottom(),
                                                  topFace.getWidth(), r.getBottom() - topFace.getBottom() - 2.0f);
        juce::ColourGradient bevGrad(down ? juce::Colour(0xFF355C70) : juce::Colour(0xFF4B515B),
                                     bevel.getCentreX(), bevel.getY(),
                                     juce::Colour(0xFF0E1014),
                                     bevel.getCentreX(), bevel.getBottom(), false);
        g.setGradientFill(bevGrad);
        g.fillRoundedRectangle(bevel, 1.2f);

        // Crisp specular highlight line on chamfer ridge
        g.setColour(down ? juce::Colour(0xFF5EE8FF).withAlpha(0.75f) : juce::Colour(0xFF8B94A2).withAlpha(0.55f));
        g.drawLine(topFace.getX() + 1.0f, topFace.getBottom(), topFace.getRight() - 1.0f, topFace.getBottom(), 1.15f);
        g.setColour(juce::Colour(0xFF646C78).withAlpha(0.36f));
        g.drawVerticalLine(static_cast<int>(topFace.getX()), topFace.getY(), topFace.getBottom());
    }
}

} // namespace dm12ui

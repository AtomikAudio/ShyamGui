#pragma once
#include <JuceHeader.h>
#include "BrandTheme.h"
#include "ProjectData.h"
#include "AppSettings.h"
#include "AcousticEngine.h"

// ---------------------------------------------------------------------------
// ReportExport - composes a professional, client-ready heatmap sheet (PNG).
// It does NOT touch heatmap generation: the already-rendered plot image (with
// its colour legend, grid, speakers and caption) is embedded as-is, wrapped in
// a branded header, a project-details block and a data footer.
// ---------------------------------------------------------------------------
namespace ReportExport
{
    inline juce::Image renderHeatmapSheet (const juce::Image& plotImg,
                                           const ProjectData& proj,
                                           const SimParams&   p,
                                           const SimResult&   r,
                                           const juce::String& reportTitle = "SPL Coverage Heatmap")
    {
        const juce::Colour ink     (0xff20242a);
        const juce::Colour subInk  (0xff5b6068);
        const juce::Colour line    (0xffd5d8de);
        const juce::Colour panelBg (0xfff5f6f8);
        const juce::Colour headerBg = Brand::charcoal();

        const int margin   = 44;
        const int headerH  = 104;
        const int metaH    = 116;
        const int footerH  = 56;
        const int gap      = 18;

        const int canvasW  = 1300;
        const int contentW = canvasW - 2 * margin;

        // Scale the plot to the content width, preserving aspect.
        const int pw = juce::jmax (1, plotImg.getWidth());
        const int ph = juce::jmax (1, plotImg.getHeight());
        const int plotW = contentW;
        const int plotH = (int) std::round ((double) plotW * ph / pw);

        const int canvasH = margin + headerH + gap + metaH + gap + plotH + gap + footerH + margin;

        juce::Image img (juce::Image::RGB, canvasW, canvasH, true);
        juce::Graphics g (img);
        g.fillAll (juce::Colours::white);

        int y = margin;

        // ---- Header band --------------------------------------------------
        juce::Rectangle<int> header (margin, y, contentW, headerH);
        g.setColour (headerBg);
        g.fillRoundedRectangle (header.toFloat(), 6.0f);

        if (auto logo = Brand::createLogo (Brand::white()))
            logo->drawWithin (g, juce::Rectangle<float> ((float) margin + 22, (float) y + 26, 210.0f, 52.0f),
                              juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yMid
                            | juce::RectanglePlacement::onlyReduceInSize, 1.0f);

        g.setColour (juce::Colours::white);
        g.setFont (Brand::tech (22.0f, true));
        g.drawText ("ACOUSTIC SIMULATION ENGINE",
                    header.getRight() - 560, y + 26, 540, 26, juce::Justification::centredRight);
        g.setColour (Brand::accent());
        g.setFont (Brand::tech (15.0f, true));
        g.drawText (reportTitle.toUpperCase(),
                    header.getRight() - 560, y + 56, 540, 22, juce::Justification::centredRight);

        y += headerH + gap;

        // ---- Project details block ---------------------------------------
        juce::Rectangle<int> meta (margin, y, contentW, metaH);
        g.setColour (panelBg);
        g.fillRoundedRectangle (meta.toFloat(), 6.0f);
        g.setColour (line);
        g.drawRoundedRectangle (meta.toFloat(), 6.0f, 1.0f);

        auto drawPair = [&] (int cx, int cy, int cw, const juce::String& k, const juce::String& v)
        {
            g.setColour (subInk);
            g.setFont (Brand::tech (11.0f, true));
            g.drawText (k.toUpperCase(), cx, cy, cw, 14, juce::Justification::topLeft);
            g.setColour (ink);
            g.setFont (Brand::tech (15.0f));
            g.drawText (v.isEmpty() ? juce::String ("-") : v, cx, cy + 15, cw, 20, juce::Justification::topLeft);
        };

        const auto& m = proj.meta;
        const int colW = (contentW - 60) / 3;
        const int c0 = margin + 20, c1 = c0 + colW + 10, c2 = c1 + colW + 10;
        int ry = y + 16, rgap = 48;
        drawPair (c0, ry,        colW, "Project",  m.projectName);
        drawPair (c1, ry,        colW, "Engineer", m.engineerName);
        drawPair (c2, ry,        colW, "Owner",    m.ownerName);
        drawPair (c0, ry + rgap, colW, "Date",     m.date);
        drawPair (c1, ry + rgap, colW, "City",     m.city);
        drawPair (c2, ry + rgap, colW, "Country",  m.country);

        y += metaH + gap;

        // ---- Heatmap ------------------------------------------------------
        juce::Rectangle<int> plotBox (margin, y, plotW, plotH);
        g.setColour (Brand::charcoal());
        g.fillRect (plotBox);
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (plotImg, plotBox.toFloat(), juce::RectanglePlacement::stretchToFit);
        g.setColour (line);
        g.drawRect (plotBox, 1);

        y += plotH + gap;

        // ---- Footer (heatmap data) ---------------------------------------
        const juce::String u = Units::lengthUnit();
        int nDev = 0; for (const auto& s : p.speakers) if (s.enabled) ++nDev;
        const juce::String facts =
            "Frequency: " + juce::String ((int) p.frequency) + " Hz       "
            "Scale: Relative SPL (dB)       "
            "Range: 0 to " + juce::String ((int) p.dBfloor) + " dB       "
            "Wavelength: " + juce::String (Units::metresToDisplay (r.lambda), 2) + " " + u + "       "
            "Devices: " + juce::String (nDev) + "       "
            "Directivity: " + juce::String (r.usedMeasuredDirectivity ? "measured" : "model");

        g.setColour (subInk);
        g.setFont (Brand::mono (12.0f));
        g.drawText (facts, margin, y + 8, contentW, 18, juce::Justification::centredLeft);
        g.setColour (line);
        g.drawLine ((float) margin, (float) y, (float) (margin + contentW), (float) y, 1.0f);
        g.setColour (subInk);
        g.setFont (Brand::mono (11.0f));
        g.drawText ("Generated " + juce::Time::getCurrentTime().formatted ("%d %b %Y  %H:%M")
                    + "   |   Atomik Acoustic Simulation Engine v1.0",
                    margin, y + 30, contentW, 16, juce::Justification::centredLeft);

        return img;
    }
}

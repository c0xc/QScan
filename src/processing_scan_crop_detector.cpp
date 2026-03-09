/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (p@c0xc.net)
** This file is part of QScan.
**
** QScan is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** QScan is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

/**
 * SEITENRANDERKENNUNG - Grundidee - Philip, 2026-03-03
 *
 * Zunaechst habe ich mir fertige Code-Schnipsel zusammenkopiert,
 * die "irgendwas mit Kanten" machen, um experimentieren zu koennen.
 * Das hat natuerlich nicht funktioniert, das hatte ich auch nicht erwartet.
 *
 * Dann habe ich Test-Scans gemacht und mir dabei ueberlegt,
 * wie man solch einen Erkennungsmechanismus konfigurieren soll
 * (man findet diverse Grenzwerte und Konstanten, die Annahmen
 * zum Anwendungsfall beinhalten) und was ich eigentlich von
 * dem Programm erwarte.
 *
 * Beispielsweise erscheint es mir nicht sinnvoll, das Bild an den vier
 * Achsen zur Bildmitte auf den ersten signifikanten Helligkeitsunterschied
 * abzutasten. Hier will ich festhalten, wie ich den Algorithmus im Kern
 * definiere, abseits von Detailfragen (Feinjustierungen):
 *
 * Es gilt die Annahme, dass ein Dokument immer an ein bis zwei Raendern
 * des Glases am Rand liegt (eigentlich immer an 2; etwas wie eine Quittung
 * koennte zwar auch horizontal mittig und am oberen Rand ausgerichtet
 * eingelegt werden, aber das waere schon ein Ausnahmefall, dessen Vorteil
 * ich nicht sehe und den ich nicht beruecksichtigen will).
 *
 * Andernfalls laege es schief, denn kein Otto-Scanbesitzer kann etwas
 * gerade auflegen, ohne es an den Rand zu schieben. Ich gehe auch davon aus,
 * dass ein entsprechend ausgerichtetes Dokument im digitalisierten Bild am
 * Rand beginnt, also dass der Scanner keine Bildpunkte uebermittelt,
 * die ausserhalb des Randes liegen.
 *
 * Meine Grundidee bestand also darin, die zwei Seiten zu identifizieren,
 * an denen das Dokument beginnt, wobei die anderen beiden Seiten die
 * Schutzmatte ueber dem leeren Glas zeigen, und dann von diesen Seiten
 * an den Mittelpunktachsen zu suchen, bis ein signifikanter
 * Helligkeitsunterschied gefunden wird.
 *
 * Die Bedingung "Farbe an gegenueberliegenden Seiten fast identisch"
 * ist in Klammern zu sehen, denn schon bei kariertem Papier waere das
 * eine falsche Annahme. In solchen Faellen muesste man sich auf den
 * "signifikanten" Helligkeitsunterschied beschraenken und hoffen,
 * dass es keinen solchen auf leerem Glas gibt (ich glaube,
 * der Epson V700 war da etwas besonders).
 *
 * Dies entspricht auch dem, was man im Kopf macht - das Auge sucht den
 * Blattrand. Beifang: Vorschauscans in SW enthalten manchmal keinen
 * sichtbaren Blattrand mehr. Hier kann man kein zuverlaessiges Ergebnis
 * erwarten, aber der Algorithmus sollte nicht einen beliebig kleinen Rand
 * um irgendeine Textzeile machen.
 *
 * Stattdessen waere es dafuer fast sinnvoller, vom Auflagenbereich die
 * erwartete A4-Dimension zu errechnen, wenn diese bekannt ist.
 * Ausserdem orientieren wir uns an Flachbettscans. ADF ist anders.
 * Der Dokumentenscanner von Fujitsu erkennt sogar die tatsaechliche Groesse
 * (selbst bei Foto-Abzug) und macht Randerkennung damit ueberfluessig.
 *
 * REVIDIERTER PLAN - Philip, 2026-03-08
 *
 * Ziel fuer Preview-Scans:
 * -Wenn sichtbare Papierkante vorhanden: Papierkante nutzen
 * -Wenn nicht sichtbar: auf Inhaltskante (Text/Grafik) zurueckfallen
 * -Nie "kein Ergebnis" nur weil Papierkante fehlt
 *
 * Trennung der Verantwortung:
 * -lineDeltaSignal(...):
 *  Liefert pro aktueller Suchposition (x oder y) ein kompaktes Signal
 *  fuer die gesamte imaginierte Scanlinie (gesampelte Punkte),
 *  z.B. Papier-Delta, Ink-Signal, Aktiv-Flag
 * -isSignificantRun(...):
 *  Bewertet mehrere aufeinanderfolgende Signale im Bandscan
 *  (Fenster/Run-Logik), um Staub-Einzeltreffer auszufiltern
 * -detectEdgeWithFallback(...):
 *  Steuert die Reihenfolge: zuerst Papierkante probieren,
 *  bei zu schwacher Evidenz auf Inhaltskante gehen
 *
 * Wichtiger Punkt:
 * Es werden nicht alle Rohdeltas gespeichert, sondern pro Bandposition
 * nur "detektierte"/verdichtete Signale. Genau das reicht aus,
 * um spaeter Signifikanz fuer das Gesamtbild zu beurteilen.
 *
 * PHILLICHTBAND - Philip, 2026-03-08
 *
 * Eine weitere Verfeinerung erscheint mir sinnvoll: statt die imaginierte
 * Scanlinie nur als 1 Pixel breite Linie zu betrachten, kann man sie als
 * kleines Lichtband auffassen, etwa 10 Pixel breit.
 *
 * Die Grundidee ist, dass ein einzelner schwarzer Punkt am Ende einer
 * laengeren Textzeile sonst leicht wie Staub wirkt, wenn genau an der
 * aktuellen Position nur ein einzelner Bildpunkt ueber dem Schwellwert
 * liegt. Mit einem Lichtband fragt man nicht mehr nur: "Ist genau hier
 * etwas?", sondern eher: "Ist in den naechsten wenigen Pixeln genug, um
 * das als zusammengehoeriges Signal zu werten?"
 *
 * Fuer Staub sollte die Antwort meist Nein sein, fuer Text oder Grafik
 * eher Ja. Das waere also keine voellig andere Logik, sondern dieselbe
 * Suche mit robusterer lokaler Zusammenfassung.
 */

#include <algorithm>

#include <QImage>
#include <QtGlobal>
#include <QtMath>

#include "processing/scan_crop_detector.hpp"

namespace
{

using PresentationStep = ScanCropDetector::DetectOptions::PresentationStep;

int
deltaFromPercent(qreal percent)
{
    const qreal clamped = qBound((qreal)0.0, percent, (qreal)100.0);
    return qBound(1, (int)qRound(clamped * 255.0 / 100.0), 255);
}

//==============================================================================
//Helper: edge background sampling and content detection
//==============================================================================

struct EdgeBackground
{
    int top = 255;
    int bottom = 255;
    int left = 255;
    int right = 255;
};

class DetectionHelper
{
public:

    explicit
    DetectionHelper(const QImage &input,
                    const ScanCropDetector::Config &cfg,
                    const std::function<void(const PresentationStep &)> &presentation_callback)
        : m_input(input),
          m_config(cfg),
          m_presentation_callback(presentation_callback),
          m_full(input.isNull() ? QRect() : input.rect()),
          m_work(prepareWorkImage(input, cfg)),
          m_w(m_work.width()),
          m_h(m_work.height()),
          m_stride_x(qMax(1, m_w / cfg.stride_divisor)),
          m_stride_y(qMax(1, m_h / cfg.stride_divisor))
    {
        m_bg = sampleEdgeBackground();
    }

    bool
    isValid() const
    {
        return !m_input.isNull() && m_input.width() > 0 && m_input.height() > 0 && m_w > 0 && m_h > 0;
    }

    QRect
    fullRect() const
    {
        return m_full;
    }

    //Detect content borders using given delta threshold
    QRect
    detectWithDelta(int delta) const
    {
        if (m_w <= 0 || m_h <= 0)
            return QRect();

        //For the current flatbed target case we assume the sheet is pushed into
        //the scanner's top-left corner. In that mode top/left are anchored and
        //only bottom/right need active border search.
        //The old top/left bandscan helpers remain available behind the config
        //flag so we can re-enable the generalized 4-side search later
        //without losing code.
        const int top = m_config.assume_topleft_placement ? 0 : findTopEdge(delta);
        const int bottom = findBottomEdge(delta);
        const int left = m_config.assume_topleft_placement ? 0 : findLeftEdge(delta);
        const int right = findRightEdge(delta);

        if (top < 0 || bottom < 0 || left < 0 || right < 0)
            return QRect();
        if (right <= left || bottom <= top)
            return QRect();

        //Add 1px margin
        const int l = qMax(0, left - 1);
        const int t = qMax(0, top - 1);
        const int r = qMin(m_w - 1, right + 1);
        const int b = qMin(m_h - 1, bottom + 1);

        const QRect work_rect(QPoint(l, t), QPoint(r, b));
        if (!work_rect.isValid() || work_rect.isNull())
            return QRect();

        return mapWorkToInput(work_rect);
    }

    //Check if two rects are approximately equal (normalized comparison)
    bool
    approxEqual(const QRect &a, const QRect &b) const
    {
        if (a == b)
            return true;
        if (!a.isValid() || a.isNull() || !b.isValid() || b.isNull())
            return false;

        const qreal eps = m_config.rect_equality_epsilon;
        const qreal ax = (qreal)a.x() / (qreal)m_input.width();
        const qreal ay = (qreal)a.y() / (qreal)m_input.height();
        const qreal aw = (qreal)a.width() / (qreal)m_input.width();
        const qreal ah = (qreal)a.height() / (qreal)m_input.height();

        const qreal bx = (qreal)b.x() / (qreal)m_input.width();
        const qreal by = (qreal)b.y() / (qreal)m_input.height();
        const qreal bw = (qreal)b.width() / (qreal)m_input.width();
        const qreal bh = (qreal)b.height() / (qreal)m_input.height();

        return qAbs(ax - bx) <= eps
            && qAbs(ay - by) <= eps
            && qAbs(aw - bw) <= eps
            && qAbs(ah - bh) <= eps;
    }

    //Add rect to list if unique
    bool
    addUnique(QVector<QRect> &rects, const QRect &cand) const
    {
        if (!cand.isValid() || cand.isNull() || cand == m_full)
            return false;
        for (const QRect &existing : rects)
        {
            if (approxEqual(existing, cand))
                return false;
        }
        rects.push_back(cand);
        return true;
    }

private:

    //==============================================================================
    //Image preprocessing
    //==============================================================================

    static QImage
    prepareWorkImage(const QImage &input, const ScanCropDetector::Config &cfg)
    {
        QImage work = input;
        if (qMax(input.width(), input.height()) > cfg.max_work_dimension)
        {
            work = input.scaled(cfg.max_work_dimension,
                                cfg.max_work_dimension,
                                Qt::KeepAspectRatio,
                                Qt::FastTransformation);
        }
        if (work.format() != QImage::Format_ARGB32 && work.format() != QImage::Format_RGB32)
            work = work.convertToFormat(QImage::Format_ARGB32);
        return work;
    }

    //==============================================================================
    //Background sampling
    //==============================================================================

    static int
    medianOr(QVector<int> &samples, int fallback)
    {
        if (samples.isEmpty())
            return fallback;
        std::sort(samples.begin(), samples.end());
        return samples[samples.size() / 2];
    }

    EdgeBackground
    sampleEdgeBackground() const
    {
        EdgeBackground bg;
        if (m_w <= 0 || m_h <= 0)
            return bg;

        QVector<int> top_samples, bottom_samples, left_samples, right_samples;
        top_samples.reserve(512);
        bottom_samples.reserve(512);
        left_samples.reserve(512);
        right_samples.reserve(512);

        const int step_x = qMax(1, m_w / 240);
        const int step_y = qMax(1, m_h / 240);
        const int inset = edgeIgnoreMargin();
        const int top_y = 0;
        const int bottom_y = qMax(0, m_h - 1 - inset);
        const int left_x = 0;
        const int right_x = qMax(0, m_w - 1 - inset);

        //For the current top-left placement target, bottom/right are the free-glass
        //sides and may carry a dark scanner-edge stripe on the outermost pixels.
        //Sample those backgrounds slightly inward so the border stripe does not
        //become the reference brightness for the actual bandscan.
        const QRgb *top_row = reinterpret_cast<const QRgb *>(m_work.constScanLine(top_y));
        const QRgb *bottom_row = reinterpret_cast<const QRgb *>(m_work.constScanLine(bottom_y));
        for (int x = 0; x < m_w; x += step_x)
        {
            top_samples.push_back(qGray(top_row[x]));
            bottom_samples.push_back(qGray(bottom_row[x]));
        }

        //Sample left and right edges
        for (int y = 0; y < m_h; y += step_y)
        {
            const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(y));
            left_samples.push_back(qGray(row[left_x]));
            right_samples.push_back(qGray(row[right_x]));
        }

        bg.top = medianOr(top_samples, 255);
        bg.bottom = medianOr(bottom_samples, 255);
        bg.left = medianOr(left_samples, 255);
        bg.right = medianOr(right_samples, 255);
        return bg;
    }

    //==============================================================================
    //Entscheidung Teil 1 und 2: aktuelles Lichtband auswerten
    //==============================================================================

    //Signal fuer genau eine aktuelle Bandposition
    //detected_points: wie viele gesampelte Punkte im Lichtband Delta zeigen
    //sampled_points: wie viele Punkte insgesamt auf diesem Lichtband geprueft wurden
    //has_relevant_activity: Entscheidung fuer diese eine aktuelle Bandposition
    struct LineDeltaInfo
    {
        int detected_points = 0;
        int sampled_points = 0;
        bool has_relevant_activity = false;
    };

    bool
    hasEnoughBandHits(int content_pixels, int total_samples) const
    {
        if (total_samples <= 0)
            return true;

        const qreal ratio = (qreal)content_pixels / (qreal)total_samples;
        if ((content_pixels >= m_config.min_content_pixels)
            && (ratio >= m_config.min_content_ratio))
            return true;

        //Bei Quittungen kann die Papierkante unsichtbar sein
        //Dann muss schon eine einzelne Textlinie als Stopp-Signal reichen
        const int sparse_hits = qMax(2, m_config.min_content_pixels);
        return content_pixels >= sparse_hits;
    }

    int
    bandWidth() const
    {
        return qMax(1, m_config.line_band_width_px);
    }

    int
    edgeIgnoreMargin() const
    {
        return qMax(0, qMax(m_config.edge_margin_px, bandWidth()));
    }

    int
    bandStart(int center, int limit) const
    {
        if (limit <= 0)
            return 0;

        const int width = qMin(limit, bandWidth());
        int start = center - width / 2;
        if (start < 0)
            start = 0;
        if (start + width > limit)
            start = limit - width;
        return qMax(0, start);
    }

    LineDeltaInfo
    sampleHorizontalLine(int y, int bg_value, int delta) const
    {
        //Teil 1: pro x-Punkt pruefen, ob irgendwo im horizontalen Lichtband Aktivitaet ist
        //Teil 2: zaehlen, ob dieses Lichtband insgesamt genug Treffer hat
        LineDeltaInfo s;
        const int band_y0 = bandStart(y, m_h);
        const int band_y1 = qMin(m_h - 1, band_y0 + bandWidth() - 1);

        for (int x = 0; x < m_w; x += m_stride_x)
        {
            bool hit = false;
            for (int band_y = band_y0; band_y <= band_y1; ++band_y)
            {
                const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(band_y));
                if (qAbs(qGray(row[x]) - bg_value) > delta)
                {
                    hit = true;
                    break;
                }
            }

            s.sampled_points++;
            if (hit)
                s.detected_points++;
        }

        s.has_relevant_activity = hasEnoughBandHits(s.detected_points, s.sampled_points);
        return s;
    }

    LineDeltaInfo
    sampleVerticalLine(int x, int bg_value, int delta) const
    {
        //Teil 1: pro y-Punkt pruefen, ob irgendwo im vertikalen Lichtband Aktivitaet ist
        //Teil 2: zaehlen, ob dieses Lichtband insgesamt genug Treffer hat
        LineDeltaInfo s;
        const int band_x0 = bandStart(x, m_w);
        const int band_x1 = qMin(m_w - 1, band_x0 + bandWidth() - 1);

        for (int y = 0; y < m_h; y += m_stride_y)
        {
            const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(y));
            bool hit = false;
            for (int band_x = band_x0; band_x <= band_x1; ++band_x)
            {
                if (qAbs(qGray(row[band_x]) - bg_value) > delta)
                {
                    hit = true;
                    break;
                }
            }

            s.sampled_points++;
            if (hit)
                s.detected_points++;
        }

        s.has_relevant_activity = hasEnoughBandHits(s.detected_points, s.sampled_points);
        return s;
    }

    bool
    rowHasContent(int y, int bg_value, int delta) const
    {
        return sampleHorizontalLine(y, bg_value, delta).has_relevant_activity;
    }

    bool
    colHasContent(int x, int bg_value, int delta) const
    {
        return sampleVerticalLine(x, bg_value, delta).has_relevant_activity;
    }

    void
    emitPresentationStep(PresentationStep::Edge edge,
                         const QRect &work_band_rect,
                         int delta,
                         const LineDeltaInfo &info,
                         bool stopped) const
    {
        if (!m_presentation_callback)
            return;

        PresentationStep step;
        step.edge = edge;
        step.band_rect = mapWorkBandToInput(work_band_rect);
        step.delta = delta;
        step.detected_points = info.detected_points;
        step.sampled_points = info.sampled_points;
        step.accepted = stopped;
        step.stopped = stopped;
        m_presentation_callback(step);
    }

    bool
    shouldIgnoreEdgeHit(PresentationStep::Edge edge, int pos) const
    {
        const int margin = edgeIgnoreMargin();
        if (margin <= 0)
            return false;

        //With the current top-left placement target, top/left are anchored
        //document sides and only bottom/right are treated as free-glass sides
        switch (edge)
        {
            case PresentationStep::Edge::Top:
                return false;

            case PresentationStep::Edge::Bottom:
                return pos >= (m_h - 1 - margin);

            case PresentationStep::Edge::Left:
                return false;

            case PresentationStep::Edge::Right:
                return pos >= (m_w - 1 - margin);
        }

        return false;
    }

    bool
    shouldIgnoreEdgeBand(PresentationStep::Edge edge, const QRect &work_band_rect) const
    {
        const int margin = edgeIgnoreMargin();
        if (margin <= 0 || !work_band_rect.isValid() || work_band_rect.isNull())
            return false;

        switch (edge)
        {
            case PresentationStep::Edge::Top:
                return false;

            case PresentationStep::Edge::Bottom:
                return work_band_rect.bottom() >= (m_h - margin);

            case PresentationStep::Edge::Left:
                return false;

            case PresentationStep::Edge::Right:
                return work_band_rect.right() >= (m_w - margin);
        }

        return false;
    }

    //==============================================================================
    //Entscheidung Teil 3: aktive Suchseiten vom Rand zur Mitte laufen lassen
    //Im aktuellen Top-Left-Modus suchen wir praktisch nur Bottom/Right aktiv
    //und stoppen pro Suchseite beim ersten relevanten Lichtband
    //==============================================================================

    int
    findTopEdge(int delta) const
    {
        for (int y = 0; y < m_h; y++)
        {
            const LineDeltaInfo info = sampleHorizontalLine(y, m_bg.top, delta);
            const QRect band_rect(0, bandStart(y, m_h), m_w, qMin(m_h, bandWidth()));
            const bool stopped = info.has_relevant_activity && !shouldIgnoreEdgeBand(PresentationStep::Edge::Top, band_rect);
            emitPresentationStep(PresentationStep::Edge::Top,
                                 band_rect,
                                 delta,
                                 info,
                                 stopped);
            if (stopped)
            {
                return y;
            }
        }
        return -1;
    }

    int
    findBottomEdge(int delta) const
    {
        for (int y = m_h - 1; y >= 0; y--)
        {
            const int band_y0 = bandStart(y, m_h);
            const int band_y1 = qMin(m_h - 1, band_y0 + bandWidth() - 1);
            const LineDeltaInfo info = sampleHorizontalLine(y, m_bg.bottom, delta);
            const QRect band_rect(0, band_y0, m_w, band_y1 - band_y0 + 1);
            const bool stopped = info.has_relevant_activity && !shouldIgnoreEdgeBand(PresentationStep::Edge::Bottom, band_rect);
            emitPresentationStep(PresentationStep::Edge::Bottom,
                                 band_rect,
                                 delta,
                                 info,
                                 stopped);
            if (stopped)
            {
                return y;
            }
        }
        return -1;
    }

    int
    findLeftEdge(int delta) const
    {
        for (int x = 0; x < m_w; x++)
        {
            const int band_x0 = bandStart(x, m_w);
            const int band_x1 = qMin(m_w - 1, band_x0 + bandWidth() - 1);
            const LineDeltaInfo info = sampleVerticalLine(x, m_bg.left, delta);
            const QRect band_rect(band_x0, 0, band_x1 - band_x0 + 1, m_h);
            const bool stopped = info.has_relevant_activity && !shouldIgnoreEdgeBand(PresentationStep::Edge::Left, band_rect);
            emitPresentationStep(PresentationStep::Edge::Left,
                                 band_rect,
                                 delta,
                                 info,
                                 stopped);
            if (stopped)
            {
                return x;
            }
        }
        return -1;
    }

    int
    findRightEdge(int delta) const
    {
        for (int x = m_w - 1; x >= 0; x--)
        {
            const int band_x0 = bandStart(x, m_w);
            const int band_x1 = qMin(m_w - 1, band_x0 + bandWidth() - 1);
            const LineDeltaInfo info = sampleVerticalLine(x, m_bg.right, delta);
            const QRect band_rect(band_x0, 0, band_x1 - band_x0 + 1, m_h);
            const bool stopped = info.has_relevant_activity && !shouldIgnoreEdgeBand(PresentationStep::Edge::Right, band_rect);
            emitPresentationStep(PresentationStep::Edge::Right,
                                 band_rect,
                                 delta,
                                 info,
                                 stopped);
            if (stopped)
            {
                return x;
            }
        }
        return -1;
    }

    //==============================================================================
    //Coordinate mapping
    //==============================================================================

    QRect
    mapWorkToInput(const QRect &work_rect) const
    {
        const qreal sx = (qreal)m_input.width() / (qreal)m_w;
        const qreal sy = (qreal)m_input.height() / (qreal)m_h;

        QRect mapped;
        mapped.setX((int)qFloor(work_rect.x() * sx));
        mapped.setY((int)qFloor(work_rect.y() * sy));
        mapped.setWidth((int)qCeil(work_rect.width() * sx));
        mapped.setHeight((int)qCeil(work_rect.height() * sy));
        mapped = mapped.intersected(m_full);

        if (!mapped.isValid() || mapped.isNull())
            return QRect();

        //Filter out tiny trims
        const int trim_l = mapped.left();
        const int trim_t = mapped.top();
        const int trim_r = m_full.right() - mapped.right();
        const int trim_b = m_full.bottom() - mapped.bottom();
        const int thresh = m_config.min_trim_threshold;
        if (trim_l <= thresh && trim_t <= thresh && trim_r <= thresh && trim_b <= thresh)
            return QRect();

        //Filter out tiny crops
        const int min_size = qMax(m_config.min_crop_size_px,
                                  qMax(m_input.width(), m_input.height()) / m_config.min_crop_size_divisor);
        if (mapped.width() < min_size || mapped.height() < min_size)
            return QRect();

        return mapped;
    }

    QRect
    mapWorkBandToInput(const QRect &work_rect) const
    {
        const qreal sx = (qreal)m_input.width() / (qreal)m_w;
        const qreal sy = (qreal)m_input.height() / (qreal)m_h;

        QRect mapped;
        mapped.setX((int)qFloor(work_rect.x() * sx));
        mapped.setY((int)qFloor(work_rect.y() * sy));
        mapped.setWidth((int)qCeil(work_rect.width() * sx));
        mapped.setHeight((int)qCeil(work_rect.height() * sy));
        return mapped.intersected(m_full);
    }

    const QImage &m_input;
    const ScanCropDetector::Config &m_config;
    const std::function<void(const PresentationStep &)> &m_presentation_callback;
    const QRect m_full;
    const QImage m_work;
    const int m_w;
    const int m_h;
    int m_stride_x;
    int m_stride_y;
    EdgeBackground m_bg;
};

} //namespace

//==============================================================================
//ScanCropDetector implementation
//==============================================================================

ScanCropDetector::Config::Config()
    : delta_levels({deltaFromPercent(8.6),
            deltaFromPercent(7.1),
            deltaFromPercent(5.5),
            deltaFromPercent(3.9),
            deltaFromPercent(3.1),
            deltaFromPercent(2.4)}),
        confident_threshold(deltaFromPercent(5.5)),
            min_content_pixels(3),
            min_content_ratio(0.08),
            line_band_width_px(10),
            assume_topleft_placement(true),
            max_work_dimension(2200),
            stride_divisor(120),
            rect_equality_epsilon(0.01),
            hint_radius_px(120),
            min_crop_size_px(60),
            min_crop_size_divisor(20),
            min_trim_threshold(2),
            edge_margin_px(10),
            edge_sample_divisor(240),
            edge_sample_reserve(512),
            edge_background_fallback(255),
            max_candidates(8)
{
}

ScanCropDetector::ScanCropDetector()
    : m_config()
{
}

ScanCropDetector::ScanCropDetector(const Config &config)
    : m_config(config)
{
}

ScanCropDetector::~ScanCropDetector() = default;

void
ScanCropDetector::setConfig(const Config &config)
{
    m_config = config;
}

ScanCropDetector::Config
ScanCropDetector::config() const
{
    return m_config;
}

void
ScanCropDetector::importConfig(const Config &config)
{
    setConfig(config);
}

ScanCropDetector::Config
ScanCropDetector::exportConfig() const
{
    return config();
}

void
ScanCropDetector::setProfile(Profile profile)
{
    m_profile = profile;
    m_config = profileConfig(profile);
}

ScanCropDetector::Profile
ScanCropDetector::profile() const
{
    return m_profile;
}

ScanCropDetector::Config
ScanCropDetector::profileConfig(Profile profile)
{
    Config cfg;

    //Apply profile-specific threshold presets
    //delta thresholds are grayscale-difference percentages converted to 0..255
    switch (profile)
    {
        case Profile::LowContrast:
            cfg.delta_levels = {deltaFromPercent(6.3),
                                deltaFromPercent(4.7),
                                deltaFromPercent(3.9),
                                deltaFromPercent(3.1),
                                deltaFromPercent(2.4),
                                deltaFromPercent(2.0),
                                deltaFromPercent(1.6)};
            cfg.confident_threshold = deltaFromPercent(3.9);
            cfg.min_content_ratio = 0.06;
            break;

        case Profile::DarkBorder:
            cfg.delta_levels = {deltaFromPercent(10.2),
                                deltaFromPercent(8.6),
                                deltaFromPercent(7.1),
                                deltaFromPercent(5.5),
                                deltaFromPercent(4.7),
                                deltaFromPercent(3.9)};
            cfg.confident_threshold = deltaFromPercent(7.1);
            cfg.min_content_ratio = 0.1;
            break;

        case Profile::Default:
        default:
            break;
    }
    return cfg;
}

//==============================================================================
// Detect borders with optional hint guidance
//==============================================================================

ScanCropDetector::DetectionResult
ScanCropDetector::detect(const QImage &input, const DetectOptions &options) const
{
    ScanCropDetector detector(options.config_override.has_value() ? *options.config_override : m_config);
    return detector.detectBorders(input,
                                  options.hint ? &*options.hint : nullptr,
                                  options.presentation_callback);
}

ScanCropDetector::DetectionResult
ScanCropDetector::detectBorders(const QImage &input, const QPointF *hint) const
{
    return detectBorders(input, hint, {});
}

ScanCropDetector::DetectionResult
ScanCropDetector::detectBorders(const QImage &input,
                                const QPointF *hint,
                                const std::function<void(const PresentationStep &)> &presentation_callback) const
{
    DetectionResult out;

    //Validate source image and helper context
    if (input.isNull() || input.width() <= 0 || input.height() <= 0)
    {
        out.status = DetectionStatus::InvalidInput;
        return out;
    }

    const DetectionHelper helper(input, m_config, presentation_callback);
    if (!helper.isValid())
    {
        out.status = DetectionStatus::InvalidInput;
        return out;
    }

    const QRect full = helper.fullRect();

    //Build optional hint region in image coordinates
    QRect hintRegion;
    if (hint)
    {
        const QPoint hintPoint(hint->x() * input.width(), hint->y() * input.height());
        const int hintRadius = m_config.hint_radius_px;
        hintRegion = QRect(hintPoint - QPoint(hintRadius, hintRadius),
                           hintPoint + QPoint(hintRadius, hintRadius)).intersected(full);
    }

    QVector<QRect> unique;
    unique.reserve(8);
    bool have_confident = false;
    bool have_best = false;
    int best_delta = 0;

    //Try configured delta levels from strong to weak and keep unique candidates
    //The first valid unique candidate is preferred; weaker thresholds often
    //expand the crop back toward the full frame on noisy scanner edges
    for (int delta : m_config.delta_levels)
    {
        const QRect cand = helper.detectWithDelta(delta);
        if (!cand.isValid() || cand.isNull() || cand == full)
            continue;

        if (hint && !cand.intersects(hintRegion))
            continue;

        const bool added = helper.addUnique(unique, cand);
        if (!added)
            continue;

        if (!have_best)
        {
            out.best = cand;
            best_delta = delta;
            have_best = true;
        }

        if (delta >= m_config.confident_threshold)
            have_confident = true;
    }

    //Fallback to full image when no candidate survives filtering
    if (unique.isEmpty())
    {
        out.best = full;
        out.confident = false;
        out.status = DetectionStatus::NoCandidate;
        return out;
    }

    out.candidates = unique;
    out.best_delta = best_delta;
    out.confident = have_best && (best_delta >= m_config.confident_threshold);
    out.status = DetectionStatus::CandidateDetected;
    return out;
}

ScanCropDetector::DetectionResult
ScanCropDetector::detectBorders(const QImage &input, const std::optional<QPointF> &hint) const
{
    return detectBorders(input, hint ? &*hint : nullptr);
}

QRectF
ScanCropDetector::toNormalized(const QRect &pixel_rect, const QImage &image)
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);

    //Reject invalid image or crop input
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return unit;
    if (!pixel_rect.isValid() || pixel_rect.isNull())
        return unit;

    //Clip to image bounds and skip full-frame crops
    const QRect full = image.rect();
    const QRect crop = pixel_rect.intersected(full);
    if (!crop.isValid() || crop.isNull() || crop == full)
        return unit;

    //Convert pixel crop to normalized unit rectangle
    QRectF norm;
    norm.setX((qreal)crop.x() / (qreal)image.width());
    norm.setY((qreal)crop.y() / (qreal)image.height());
    norm.setWidth((qreal)crop.width() / (qreal)image.width());
    norm.setHeight((qreal)crop.height() / (qreal)image.height());

    norm = norm.intersected(unit);
    if (!norm.isValid() || norm.isNull())
        return unit;

    return norm;
}

QRectF
ScanCropDetector::detectCrop(const QImage &image)
{
    ScanCropDetector detector;
    const DetectionResult r = detector.detect(image);
    if (!r.confident)
        return QRectF(0.0, 0.0, 1.0, 1.0);

    return toNormalized(r.best, image);
}

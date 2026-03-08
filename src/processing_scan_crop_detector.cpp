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
 *  Bewertet mehrere aufeinanderfolgende Signale im Sweep
 *  (Fenster/Run-Logik), um Staub-Einzeltreffer auszufiltern
 * -detectEdgeWithFallback(...):
 *  Steuert die Reihenfolge: zuerst Papierkante probieren,
 *  bei zu schwacher Evidenz auf Inhaltskante gehen
 *
 * Wichtiger Punkt:
 * Es werden nicht alle Rohdeltas gespeichert, sondern pro Sweep-Position
 * nur "detektierte"/verdichtete Signale. Genau das reicht aus,
 * um spaeter Signifikanz fuer das Gesamtbild zu beurteilen.
 */

#include <algorithm>

#include <QImage>
#include <QtGlobal>
#include <QtMath>

#include "processing/scan_crop_detector.hpp"

namespace
{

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
    DetectionHelper(const QImage &input, const ScanCropDetector::Config &cfg)
        : m_input(input),
          m_config(cfg),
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

        //Find content edges
        const int top = findTopEdge(delta);
        const int bottom = findBottomEdge(delta);
        const int left = findLeftEdge(delta);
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

        //Sample top and bottom edges
        const QRgb *top_row = reinterpret_cast<const QRgb *>(m_work.constScanLine(0));
        const QRgb *bottom_row = reinterpret_cast<const QRgb *>(m_work.constScanLine(m_h - 1));
        for (int x = 0; x < m_w; x += step_x)
        {
            top_samples.push_back(qGray(top_row[x]));
            bottom_samples.push_back(qGray(bottom_row[x]));
        }

        //Sample left and right edges
        for (int y = 0; y < m_h; y += step_y)
        {
            const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(y));
            left_samples.push_back(qGray(row[0]));
            right_samples.push_back(qGray(row[m_w - 1]));
        }

        bg.top = medianOr(top_samples, 255);
        bg.bottom = medianOr(bottom_samples, 255);
        bg.left = medianOr(left_samples, 255);
        bg.right = medianOr(right_samples, 255);
        return bg;
    }

    //==============================================================================
    //Content detection (row/column scanning)
    //==============================================================================

    //Signalzusammenfassung einer einzelnen imaginaeren Scanlinie
    //detected_points: Anzahl gesampelter Punkte mit |delta| > Schwellwert
    //sampled_points: Anzahl gesampelter Punkte auf dieser Linie
    //longest_hit_run: Laengste zusammenhaengende Treffer-Serie auf der Linie
    //has_relevant_activity: Gesamtentscheidung, ob genug signifikante Delta-Treffer
    //auf dieser aktuellen Scanlinienposition gefunden wurden
    struct LineDeltaInfo
    {
        int detected_points = 0;
        int sampled_points = 0;
        int longest_hit_run = 0;
        bool has_relevant_activity = false;
    };

    bool
    hasEnoughContent(int content_pixels, int total_samples) const
    {
        if (total_samples <= 0)
            return true;

        const qreal ratio = (qreal)content_pixels / (qreal)total_samples;
        return (content_pixels >= m_config.min_content_pixels)
            && (ratio >= m_config.min_content_ratio);
    }

    bool
    hasStableRun(int run_length) const
    {
        //Lauflaengen-Entscheidung im Kantenlauf:
        //"stable run" bedeutet genug aufeinanderfolgende Treffer-Positionen
        //(nicht zu verwechseln mit has_relevant_activity pro einzelner Scanlinienposition)
        return run_length >= m_config.min_run_length;
    }

    bool
    hasSignificantHitWindow(int hits_in_window, int min_hits) const
    {
        //Fenster-Entscheidung fuer sparse fallback
        //sollte zentral und testbar bleiben
        return hits_in_window >= min_hits;
    }

    LineDeltaInfo
    sampleHorizontalLine(int y, int bg_value, int delta) const
    {
        //Imaginaere Scanlinie horizontal: y ist fix, x laeuft ueber das Bild
        LineDeltaInfo s;
        const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(y));
        int run = 0;

        for (int x = 0; x < m_w; x += m_stride_x)
        {
            const bool hit = qAbs(qGray(row[x]) - bg_value) > delta;
            s.sampled_points++;
            if (hit)
            {
                s.detected_points++;
                run++;
                s.longest_hit_run = qMax(s.longest_hit_run, run);
            }
            else
            {
                run = 0;
            }
        }

        s.has_relevant_activity = hasEnoughContent(s.detected_points, s.sampled_points);
        return s;
    }

    LineDeltaInfo
    sampleVerticalLine(int x, int bg_value, int delta) const
    {
        //Imaginaere Scanlinie vertikal: x ist fix, y laeuft ueber das Bild
        LineDeltaInfo s;
        int run = 0;

        for (int y = 0; y < m_h; y += m_stride_y)
        {
            const QRgb *row = reinterpret_cast<const QRgb *>(m_work.constScanLine(y));
            const bool hit = qAbs(qGray(row[x]) - bg_value) > delta;
            s.sampled_points++;
            if (hit)
            {
                s.detected_points++;
                run++;
                s.longest_hit_run = qMax(s.longest_hit_run, run);
            }
            else
            {
                run = 0;
            }
        }

        s.has_relevant_activity = hasEnoughContent(s.detected_points, s.sampled_points);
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

    int
    colContentHits(int x, int bg_value, int delta) const
    {
        return sampleVerticalLine(x, bg_value, delta).detected_points;
    }

    int
    rowContentHits(int y, int bg_value, int delta) const
    {
        return sampleHorizontalLine(y, bg_value, delta).detected_points;
    }

    QVector<quint8>
    buildVerticalHitFlags(int bg_value, int delta) const
    {
        //Trefferkarte pro x-Position fuer vertikale Scanlinien
        QVector<quint8> hit_flags(m_w, 0);
        for (int x = 0; x < m_w; x++)
        {
            const int hits = colContentHits(x, bg_value, delta);
            if (hits >= m_config.min_content_pixels)
                hit_flags[x] = 1;
        }
        return hit_flags;
    }

    QVector<quint8>
    buildHorizontalHitFlags(int bg_value, int delta) const
    {
        //Trefferkarte pro y-Position fuer horizontale Scanlinien
        QVector<quint8> hit_flags(m_h, 0);
        for (int y = 0; y < m_h; y++)
        {
            const int hits = rowContentHits(y, bg_value, delta);
            if (hits >= m_config.min_content_pixels)
                hit_flags[y] = 1;
        }
        return hit_flags;
    }

    int
    findEdgeWindowedFromStart(const QVector<quint8> &hit_flags, int min_hits) const
    {
        const int n = hit_flags.size();
        if (n <= 0)
            return -1;

        const int window = qMax(24, m_config.min_run_length * 8);
        if (window >= n)
            return -1;

        int sum = 0;
        for (int p = 0; p < n; p++)
        {
            sum += hit_flags[p];

            const int remove_idx = p - window;
            if (remove_idx >= 0)
                sum -= hit_flags[remove_idx];

            const int left = p - window + 1;
            if (left < 0)
                continue;

            if (hasSignificantHitWindow(sum, min_hits))
            {
                for (int q = left; q <= p; q++)
                {
                    if (hit_flags[q] != 0)
                        return q;
                }
            }
        }

        return -1;
    }

    int
    findEdgeWindowedFromEnd(const QVector<quint8> &hit_flags, int min_hits) const
    {
        const int n = hit_flags.size();
        if (n <= 0)
            return -1;

        const int window = qMax(24, m_config.min_run_length * 8);
        if (window >= n)
            return -1;

        int sum = 0;
        for (int p = n - 1; p >= 0; p--)
        {
            sum += hit_flags[p];

            const int remove_idx = p + window;
            if (remove_idx < n)
                sum -= hit_flags[remove_idx];

            const int right = p + window - 1;
            if (right >= n)
                continue;

            if (hasSignificantHitWindow(sum, min_hits))
            {
                for (int q = right; q >= p; q--)
                {
                    if (hit_flags[q] != 0)
                        return q;
                }
            }
        }

        return -1;
    }

    //==============================================================================
    //Edge finding (scan from each side until content found)
    //==============================================================================

    int
    findTopEdgeStrict(int delta) const
    {
        //Kantenlauf A: obere Kante -> Bildmitte (durchgehende Treffer)
        //imaginare Scanlinie pro Schritt: horizontal (fixes y)
        int run = 0;
        for (int y = 0; y < m_h; y++)
        {
            if (rowHasContent(y, m_bg.top, delta))
            {
                run++;
                if (hasStableRun(run))
                    return y - run + 1;
            }
            else
            {
                run = 0;
            }
        }
        return -1;
    }

    int
    findTopEdge(int delta) const
    {
        //Controller fuer obere Kante
        const int strict_edge = findTopEdgeStrict(delta);
        if (strict_edge >= 0)
            return strict_edge;

        const QVector<quint8> hit_flags = buildHorizontalHitFlags(m_bg.top, delta);
        const int min_hits = qMax(m_config.min_run_length, qMax(24, m_config.min_run_length * 8) / 5);
        return findEdgeWindowedFromStart(hit_flags, min_hits);
    }

    int
    findBottomEdgeStrict(int delta) const
    {
        //Kantenlauf A: untere Kante -> Bildmitte (durchgehende Treffer)
        //imaginare Scanlinie pro Schritt: horizontal (fixes y)
        int run = 0;
        for (int y = m_h - 1; y >= 0; y--)
        {
            if (rowHasContent(y, m_bg.bottom, delta))
            {
                run++;
                if (hasStableRun(run))
                    return y + run - 1;
            }
            else
            {
                run = 0;
            }
        }
        return -1;
    }

    int
    findBottomEdge(int delta) const
    {
        //Controller fuer untere Kante
        const int strict_edge = findBottomEdgeStrict(delta);
        if (strict_edge >= 0)
            return strict_edge;

        const QVector<quint8> hit_flags = buildHorizontalHitFlags(m_bg.bottom, delta);
        const int min_hits = qMax(m_config.min_run_length, qMax(24, m_config.min_run_length * 8) / 5);
        return findEdgeWindowedFromEnd(hit_flags, min_hits);
    }

    int
    findLeftEdgeStrict(int delta) const
    {
        //Kantenlauf A: linke Kante -> Bildmitte (durchgehende Treffer)
        //imaginare Scanlinie pro Schritt: vertikal (fixes x)
        int run = 0;
        for (int x = 0; x < m_w; x++)
        {
            if (colHasContent(x, m_bg.left, delta))
            {
                run++;
                if (hasStableRun(run))
                    return x - run + 1;
            }
            else
            {
                run = 0;
            }
        }
        return -1;
    }

    int
    findLeftEdge(int delta) const
    {
        //Controller fuer linke Kante
        const int strict_edge = findLeftEdgeStrict(delta);
        if (strict_edge >= 0)
            return strict_edge;

        const QVector<quint8> hit_flags = buildVerticalHitFlags(m_bg.left, delta);
        const int min_hits = qMax(m_config.min_run_length, qMax(24, m_config.min_run_length * 8) / 5);
        return findEdgeWindowedFromStart(hit_flags, min_hits);
    }

    int
    findRightEdgeStrict(int delta) const
    {
        //Kantenlauf A: rechte Kante -> Bildmitte (durchgehende Treffer)
        //imaginare Scanlinie pro Schritt: vertikal (fixes x)
        int run = 0;
        for (int x = m_w - 1; x >= 0; x--)
        {
            if (colHasContent(x, m_bg.right, delta))
            {
                run++;
                if (hasStableRun(run))
                    return x + run - 1;
            }
            else
            {
                run = 0;
            }
        }
        return -1;
    }

    int
    findRightEdge(int delta) const
    {
        //Controller fuer rechte Kante:
        //1) durchgehende Treffer, 2) unterbrochene Treffer per Fenster
        const int strict_edge = findRightEdgeStrict(delta);
        if (strict_edge >= 0)
            return strict_edge;

        const QVector<quint8> hit_flags = buildVerticalHitFlags(m_bg.right, delta);
        const int min_hits = qMax(m_config.min_run_length, qMax(24, m_config.min_run_length * 8) / 5);
        return findEdgeWindowedFromEnd(hit_flags, min_hits);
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

    const QImage &m_input;
    const ScanCropDetector::Config &m_config;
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
        : delta_levels({22, 18, 14, 10, 8, 6}),
            confident_threshold(14),
            min_content_pixels(3),
            min_content_ratio(0.08),
            min_run_length(3),
            max_work_dimension(2200),
            stride_divisor(120),
            rect_equality_epsilon(0.01),
            hint_radius_px(120),
            min_crop_size_px(60),
            min_crop_size_divisor(20),
            min_trim_threshold(2),
            edge_margin_px(0),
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
    switch (profile)
    {
        case Profile::LowContrast:
            cfg.delta_levels = {16, 12, 10, 8, 6, 5, 4};
            cfg.confident_threshold = 10;
            cfg.min_content_ratio = 0.06;
            break;

        case Profile::DarkBorder:
            cfg.delta_levels = {26, 22, 18, 14, 12, 10};
            cfg.confident_threshold = 18;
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
    return detectBorders(input, options.hint ? &*options.hint : nullptr);
}

ScanCropDetector::DetectionResult
ScanCropDetector::detectBorders(const QImage &input, const QPointF *hint) const
{
    DetectionResult out;

    //Validate source image and helper context
    if (input.isNull() || input.width() <= 0 || input.height() <= 0)
        return out;

    const DetectionHelper helper(input, m_config);
    if (!helper.isValid())
        return out;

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

    //Sweep configured delta levels and keep unique candidates
    for (int delta : m_config.delta_levels)
    {
        const QRect cand = helper.detectWithDelta(delta);
        if (!cand.isValid() || cand.isNull() || cand == full)
            continue;

        if (hint && !cand.intersects(hintRegion))
            continue;

        helper.addUnique(unique, cand);
        if (delta >= m_config.confident_threshold && !cand.isNull())
            have_confident = true;
    }

    //Fallback to full image when no candidate survives filtering
    if (unique.isEmpty())
    {
        out.best = full;
        out.confident = false;
        return out;
    }

    //Pick the largest candidate as best and return all candidates
    std::sort(unique.begin(), unique.end(), [](const QRect &a, const QRect &b)
    {
        const qint64 aa = (qint64)a.width() * (qint64)a.height();
        const qint64 bb = (qint64)b.width() * (qint64)b.height();
        return aa > bb;
    });

    out.best = unique[0];
    out.candidates = unique;
    out.confident = have_confident;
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

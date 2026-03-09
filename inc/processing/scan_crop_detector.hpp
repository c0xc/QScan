/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (philip@c0xc.net)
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

#ifndef PROCESSING_SCAN_CROP_DETECTOR_HPP
#define PROCESSING_SCAN_CROP_DETECTOR_HPP

#include <functional>
#include <optional>

#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QtGlobal>
#include <QVector>

class QImage;

//Detects content borders in scanned images (flatbed/ADF scanners)
//Expects right-angled documents with clear background
class ScanCropDetector
{
public:

    enum class Profile
    {
        Default,
        LowContrast,
        DarkBorder
    };

    //Configuration for border detection algorithm
    struct Config
    {
        Config();

        //Threshold levels for border detection (grayscale difference from background)
        QVector<int> delta_levels;
        int confident_threshold;

        //Content detection parameters
        int min_content_pixels;
        double min_content_ratio;
        int line_band_width_px;
        bool assume_topleft_placement;

        //Image processing
        int max_work_dimension;
        int stride_divisor;
        double rect_equality_epsilon;

        //Hint guidance
        int hint_radius_px;

        //Result filtering
        int min_crop_size_px;
        int min_crop_size_divisor;
        int min_trim_threshold;

        //Background sampling and candidate handling
        int edge_margin_px;
        int edge_sample_divisor;
        int edge_sample_reserve;
        int edge_background_fallback;
        int max_candidates;

        int dynamic_trim_threshold(int image_width, int image_height) const
        {
            const int min_dim = qMin(image_width, image_height);
            return qMax(1, min_dim / 100);
        }
    };

    struct DetectOptions
    {
        struct PresentationStep
        {
            enum class Edge
            {
                Top,
                Bottom,
                Left,
                Right
            };

            Edge edge;
            QRect band_rect;
            int delta;
            int detected_points;
            int sampled_points;
            bool accepted;
            bool stopped;

            PresentationStep()
                : edge(Edge::Top),
                  band_rect(),
                  delta(0),
                  detected_points(0),
                  sampled_points(0),
                  accepted(false),
                  stopped(false)
            {
            }
        };

        std::optional<QPointF> hint;
        std::optional<Config> config_override;
        std::function<void(const PresentationStep &)> presentation_callback;

        DetectOptions()
            : hint(std::nullopt),
              config_override(std::nullopt),
              presentation_callback()
        {
        }
    };

    enum class DetectionStatus
    {
        InvalidInput,
        NoCandidate,
        CandidateDetected
    };

    struct DetectionResult
    {
        QRect best;
        QVector<QRect> candidates;
        bool confident;
        DetectionStatus status;
        int best_delta;

        DetectionResult()
            : best(),
              candidates(),
              confident(false),
              status(DetectionStatus::InvalidInput),
              best_delta(0)
        {
        }
    };

    ScanCropDetector();
    explicit ScanCropDetector(const Config &config);

    ~ScanCropDetector();

    void
    setConfig(const Config &config);

    void
    importConfig(const Config &config);

    Config
    config() const;

    Config
    exportConfig() const;

    void
    setProfile(Profile profile);

    Profile
    profile() const;

    static Config
    profileConfig(Profile profile);

    //Main detection: analyzes image and returns detected borders
    DetectionResult
    detect(const QImage &input, const DetectOptions &options = DetectOptions()) const;

    //Compatibility/API helper used by existing call sites
    //hint is normalized (0.0-1.0) when provided
    DetectionResult
    detectBorders(const QImage &input, const QPointF *hint = nullptr) const;

    DetectionResult
    detectBorders(const QImage &input,
                  const QPointF *hint,
                  const std::function<void(const DetectOptions::PresentationStep &)> &presentation_callback) const;

    //Optional-hint overload for call sites that already carry std::optional
    DetectionResult
    detectBorders(const QImage &input, const std::optional<QPointF> &hint) const;

    //Convert pixel rect to normalized coordinates (0.0-1.0)
    static QRectF
    toNormalized(const QRect &pixel_rect, const QImage &image);

    //Detect and return normalized crop rect (convenience wrapper)
    static QRectF
    detectCrop(const QImage &image);

private:

    Config m_config;
    Profile m_profile;

};

#endif //PROCESSING_SCAN_CROP_DETECTOR_HPP

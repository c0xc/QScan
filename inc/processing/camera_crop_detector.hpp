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

#ifndef PROCESSING_CAMERA_CROP_DETECTOR_HPP
#define PROCESSING_CAMERA_CROP_DETECTOR_HPP

#include <QPolygonF>
#include <QVector>

class QImage;

//Detects document borders in camera/webcam images
//Handles angled documents and varying lighting conditions
class CameraCropDetector
{
public:

    //Configuration for document detection algorithm
    struct Config
    {
        //Preprocessing: noise reduction
        int bilateral_diameter = 9;
        double bilateral_sigma_color = 75.0;
        double bilateral_sigma_space = 75.0;

        //Edge detection: multiple attempts with different sensitivities
        struct CannyParams
        {
            double low_threshold;
            double high_threshold;
        };
        QVector<CannyParams> canny_attempts = {
            {50.0, 150.0},   //Default sensitivity
            {30.0, 100.0},   //Higher sensitivity for low contrast
            {75.0, 200.0}    //Lower sensitivity for noisy images
        };

        //Morphological operations
        int morph_close_kernel = 5;
        int morph_close_iterations = 1;
        int dilate_kernel = 3;
        int dilate_iterations = 1;

        //Contour filtering
        double min_area_ratio = 0.05;
        double max_area_ratio = 0.95;
        double approx_epsilon_factor = 0.04;
        double min_confidence = 0.5;

        //Adaptive threshold fallback
        bool use_adaptive_fallback = true;
        int adaptive_block_size = 11;
        double adaptive_c = 2.0;
    };

    struct DetectedDocument
    {
        QPolygonF corners;
        double confidence;

        DetectedDocument()
            : corners(),
              confidence(0.0)
        {
        }

        bool
        isValid() const
        {
            return confidence > 0.5 && corners.size() == 4;
        }
    };

    CameraCropDetector();
    explicit CameraCropDetector(const Config &config);

    bool
    isAvailable() const;

    void
    setConfig(const Config &config);

    Config
    config() const;

    //Main detection: finds document quad in camera image
    DetectedDocument
    detectDocument(const QImage &input) const;

private:

    Config m_config;

};

#endif //PROCESSING_CAMERA_CROP_DETECTOR_HPP

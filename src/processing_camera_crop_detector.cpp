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

#include <algorithm>

#ifdef HAVE_OPENCV
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#endif

#include <QImage>

#include "processing/camera_crop_detector.hpp"

#ifdef HAVE_OPENCV

namespace
{

//==============================================================================
//Helper: OpenCV conversions
//==============================================================================

cv::Mat
qimageToMat(const QImage &img, QImage *backing)
{
    *backing = img.convertToFormat(QImage::Format_RGBA8888);
    return cv::Mat(backing->height(),
                   backing->width(),
                   CV_8UC4,
                   const_cast<uchar *>(backing->constBits()),
                   (size_t)backing->bytesPerLine());
}

double
clamp01(double v)
{
    if (v < 0.0)
        return 0.0;
    if (v > 1.0)
        return 1.0;
    return v;
}

//==============================================================================
//Helper: quad ordering (top-left, top-right, bottom-right, bottom-left)
//==============================================================================

std::vector<cv::Point2f>
orderQuadCorners(const std::vector<cv::Point2f> &pts)
{
    if (pts.size() != 4)
        return pts;

    std::vector<cv::Point2f> out(4);

    double best_sum_min = 1e100;
    double best_sum_max = -1e100;
    double best_diff_min = 1e100;
    double best_diff_max = -1e100;

    int idx_sum_min = 0;
    int idx_sum_max = 0;
    int idx_diff_min = 0;
    int idx_diff_max = 0;

    for (int i = 0; i < 4; ++i)
    {
        const double s = pts[i].x + pts[i].y;
        const double d = pts[i].x - pts[i].y;
        if (s < best_sum_min)
        {
            best_sum_min = s;
            idx_sum_min = i;
        }
        if (s > best_sum_max)
        {
            best_sum_max = s;
            idx_sum_max = i;
        }
        if (d < best_diff_min)
        {
            best_diff_min = d;
            idx_diff_min = i;
        }
        if (d > best_diff_max)
        {
            best_diff_max = d;
            idx_diff_max = i;
        }
    }

    out[0] = pts[idx_sum_min];      //top-left
    out[1] = pts[idx_diff_max];     //top-right
    out[2] = pts[idx_sum_max];      //bottom-right
    out[3] = pts[idx_diff_min];     //bottom-left
    return out;
}

//==============================================================================
//Helper: document detection from edge map
//==============================================================================

class DocumentFinder
{
public:

    explicit
    DocumentFinder(const CameraCropDetector::Config &cfg, const QImage &input)
        : m_config(cfg),
          m_img_area((double)input.width() * (double)input.height()),
          m_min_area(m_img_area * cfg.min_area_ratio),
          m_max_area(m_img_area * cfg.max_area_ratio)
    {
    }

    //Find best document quad from contours
    CameraCropDetector::DetectedDocument
    findBestQuad(const std::vector<std::vector<cv::Point>> &contours) const
    {
        CameraCropDetector::DetectedDocument out;

        double best_score = -1.0;
        std::vector<cv::Point2f> best_quad;

        for (const auto &contour : contours)
        {
            const double area = cv::contourArea(contour);
            if (area < m_min_area || area > m_max_area)
                continue;

            //Approximate contour to polygon
            const double peri = cv::arcLength(contour, true);
            std::vector<cv::Point> approx;
            cv::approxPolyDP(contour, approx, m_config.approx_epsilon_factor * peri, true);

            if ((int)approx.size() != 4)
                continue;
            if (!cv::isContourConvex(approx))
                continue;

            //Convert to float points
            std::vector<cv::Point2f> pts;
            pts.reserve(4);
            for (const cv::Point &p : approx)
                pts.push_back(cv::Point2f((float)p.x, (float)p.y));

            pts = orderQuadCorners(pts);

            //Score based on area and shape quality
            const cv::Rect br = cv::boundingRect(approx);
            const double rect_area = (double)br.width * (double)br.height;
            const double fill = rect_area > 0.0 ? (area / rect_area) : 0.0;

            const double area_ratio = area / m_img_area;
            const double score = area_ratio * (0.75 + 0.25 * clamp01(fill));

            if (score > best_score)
            {
                best_score = score;
                best_quad = pts;
            }
        }

        if (best_quad.size() != 4)
            return out;

        out.corners.clear();
        out.corners << QPointF(best_quad[0].x, best_quad[0].y)
                    << QPointF(best_quad[1].x, best_quad[1].y)
                    << QPointF(best_quad[2].x, best_quad[2].y)
                    << QPointF(best_quad[3].x, best_quad[3].y);

        out.confidence = clamp01(best_score * 2.0);
        return out;
    }

private:

    const CameraCropDetector::Config &m_config;
    const double m_img_area;
    const double m_min_area;
    const double m_max_area;
};

} //namespace

#endif //HAVE_OPENCV

//==============================================================================
//CameraCropDetector implementation
//==============================================================================

CameraCropDetector::CameraCropDetector()
    : m_config()
{
}

CameraCropDetector::CameraCropDetector(const Config &config)
    : m_config(config)
{
}

bool
CameraCropDetector::isAvailable() const
{
#ifdef HAVE_OPENCV
    return true;
#else
    return false;
#endif
}

void
CameraCropDetector::setConfig(const Config &config)
{
    m_config = config;
}

CameraCropDetector::Config
CameraCropDetector::config() const
{
    return m_config;
}

CameraCropDetector::DetectedDocument
CameraCropDetector::detectDocument(const QImage &input) const
{
#ifdef HAVE_OPENCV
    DetectedDocument out;
    if (input.isNull() || input.width() <= 0 || input.height() <= 0)
        return out;

    //==============================================================================
    //Convert to OpenCV format
    //==============================================================================

    QImage backing;
    const cv::Mat rgba = qimageToMat(input, &backing);

    cv::Mat gray;
    cv::cvtColor(rgba, gray, cv::COLOR_RGBA2GRAY);

    //==============================================================================
    //Preprocessing: bilateral filter for edge-preserving noise reduction
    //==============================================================================

    cv::Mat filtered;
    cv::bilateralFilter(gray, filtered,
                        m_config.bilateral_diameter,
                        m_config.bilateral_sigma_color,
                        m_config.bilateral_sigma_space);

    //==============================================================================
    //Try multiple Canny thresholds
    //==============================================================================

    const DocumentFinder finder(m_config, input);
    DetectedDocument best_result;

    for (const Config::CannyParams &canny : m_config.canny_attempts)
    {
        cv::Mat edges;
        cv::Canny(filtered, edges, canny.low_threshold, canny.high_threshold);

        //Morphological close to connect nearby edges
        cv::Mat kernel_close = cv::getStructuringElement(cv::MORPH_RECT,
                                                          cv::Size(m_config.morph_close_kernel,
                                                                   m_config.morph_close_kernel));
        cv::morphologyEx(edges, edges, cv::MORPH_CLOSE, kernel_close,
                         cv::Point(-1, -1), m_config.morph_close_iterations);

        //Dilate to strengthen edges
        cv::Mat kernel_dilate = cv::getStructuringElement(cv::MORPH_RECT,
                                                           cv::Size(m_config.dilate_kernel,
                                                                    m_config.dilate_kernel));
        cv::dilate(edges, edges, kernel_dilate, cv::Point(-1, -1), m_config.dilate_iterations);

        //Find contours
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(edges, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);

        const DetectedDocument result = finder.findBestQuad(contours);
        if (result.confidence > best_result.confidence)
            best_result = result;

        //Early exit if confident
        if (best_result.confidence >= 0.8)
            break;
    }

    //==============================================================================
    //Adaptive threshold fallback for difficult lighting
    //==============================================================================

    if (best_result.confidence < m_config.min_confidence && m_config.use_adaptive_fallback)
    {
        cv::Mat adaptive;
        cv::adaptiveThreshold(filtered, adaptive,
                              255,
                              cv::ADAPTIVE_THRESH_GAUSSIAN_C,
                              cv::THRESH_BINARY_INV,
                              m_config.adaptive_block_size,
                              m_config.adaptive_c);

        //Morphological close
        cv::Mat kernel_close = cv::getStructuringElement(cv::MORPH_RECT,
                                                          cv::Size(m_config.morph_close_kernel,
                                                                   m_config.morph_close_kernel));
        cv::morphologyEx(adaptive, adaptive, cv::MORPH_CLOSE, kernel_close,
                         cv::Point(-1, -1), m_config.morph_close_iterations);

        //Find contours
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(adaptive, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);

        const DetectedDocument result = finder.findBestQuad(contours);
        if (result.confidence > best_result.confidence)
            best_result = result;
    }

    return best_result;
#else
    DetectedDocument out;
    return out;
#endif
}

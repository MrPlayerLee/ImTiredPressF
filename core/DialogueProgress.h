#pragma once
#include <opencv2/imgproc.hpp>

namespace DialogueDetection
{
    // Compare bright, narrow strokes in the subtitle band. Camera motion
    // behind the text should not require a second OCR pass or a screen grab.
    class Progress
    {
    public:
        bool Unchanged(const cv::Mat& gray)
        {
            if (gray.cols < 16 || gray.rows < 16) { *this = {}; return false; }
            const cv::Rect band(gray.cols / 5, gray.rows * 3 / 4,
                                gray.cols * 3 / 5, gray.rows / 6);
            cv::Mat scaled, strokes, mask;
            cv::resize(gray(band), scaled, {480, 72}, 0, 0, cv::INTER_AREA);
            cv::morphologyEx(scaled, strokes, cv::MORPH_TOPHAT,
                cv::getStructuringElement(cv::MORPH_RECT, {5, 5}));
            cv::bitwise_and(scaled > 165, strokes > 60, mask);
            // Ignore small animated prompt details. A blank, stable band
            // still needs the fallback for low contrast or missing subtitles.
            bool same = false;
            if (!previous.empty())
            {
                same = Similar(previous, mask);
                // A moving background can change on every sample while
                // the subtitle stays put. Also compare persistent strokes
                // across three frames, requiring actual shared text detail.
                cv::Mat shared = previous & mask;
                if (!same && !persistent.empty() && cv::countNonZero(shared) >= 100)
                    same = Similar(persistent, shared);
                if (same) persistent.release();
                else persistent = shared;
            }
            previous = mask;
            return same;
        }
    private:
        static bool Similar(const cv::Mat& a, const cv::Mat& b)
        {
            return cv::countNonZero(a != b) <= 40 + cv::countNonZero(a) / 8;
        }
        cv::Mat previous, persistent;
    };
}

#include <opencv2/opencv.hpp>
#include <dlib/opencv.h>
#include <dlib/image_processing/frontal_face_detector.h>
#include <dlib/image_processing.h>
#include <iostream>
#include <vector>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <string>
#include <algorithm>
#include <Windows.h>

// --- Gaze Calibration Thresholds ---
const double FACE_SIDE_THRESHOLD = 0.50;
const double EYE_GAZE_THRESHOLD = 0.10;
const double PROFILE_FLOW_THRESHOLD = 0.22;

// --- Timer & Brightness Settings ---
const double MAX_SCREEN_TIME_SEC = 60 * 20;    // 20 minutes
const double BREAK_AND_AWAY_SEC = 20.0;        // 20-second for away reset & break duration
const int    DIMMED_BRIGHTNESS = 0;            // Brightness percentage during break

const bool   SHOW_HUD = true;                  // Show the HUD overlay

// Helper to run PowerShell without a flashing console window
std::string runHiddenPowerShell(const std::string& ps_command, bool capture_output) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (capture_output) {
        CreatePipe(&read_pipe, &write_pipe, &sa, 0);
        SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | (capture_output ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    if (capture_output) {
        si.hStdOutput = write_pipe;
        si.hStdError = write_pipe;
    }

    PROCESS_INFORMATION pi{};
    std::string cmd = "powershell.exe -NoProfile -WindowStyle Hidden -Command \"" + ps_command + "\"";

    if (CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, capture_output ? TRUE : FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (capture_output) {
            CloseHandle(write_pipe);
            write_pipe = nullptr;
        }
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }

    std::string output;
    if (capture_output) {
        if (write_pipe) CloseHandle(write_pipe);
        char buffer[128];
        DWORD bytes_read = 0;
        while (ReadFile(read_pipe, buffer, sizeof(buffer) - 1, &bytes_read, nullptr) && bytes_read > 0) {
            buffer[bytes_read] = '\0';
            output += buffer;
        }
        CloseHandle(read_pipe);
    }
    return output;
}

// Queries current Windows laptop screen brightness (0 - 100) via WMI
int getScreenBrightness() {
    std::string result = runHiddenPowerShell(
        "(Get-CimInstance -Namespace root/WMI -ClassName WmiMonitorBrightness).CurrentBrightness",
        true
    );
    try {
        return std::clamp(std::stoi(result), 0, 100);
    }
    catch (...) {
        return 80;
    }
}

// Sets Windows laptop screen brightness (0 - 100) via WMI
void setScreenBrightness(int brightness) {
    brightness = std::clamp(brightness, 0, 100);
    std::string ps_cmd =
        "Invoke-CimMethod -InputObject "
        "(Get-CimInstance -Namespace root/WMI -ClassName WmiMonitorBrightnessMethods) "
        "-MethodName WmiSetBrightness -Arguments @{Timeout=1; Brightness=" +
        std::to_string(brightness) + "} | Out-Null";
    runHiddenPowerShell(ps_cmd, false);
}

// Formats seconds into MM:SS
std::string formatTimeMMSS(double total_seconds) {
    int total = std::max(0, static_cast<int>(std::ceil(total_seconds - 0.001)));
    int mins = total / 60;
    int secs = total % 60;
    return cv::format("%02d:%02d", mins, secs);
}

// Computes horizontal pupil position inside an eye socket (0.0 = far left, 0.5 = center, 1.0 = far right)
double getEyeGazeRatio(const cv::Mat& gray,
    const dlib::full_object_detection& shape,
    int start_idx,
    cv::Point2d& out_pupil) 
{
    std::vector<cv::Point> eye_poly;
    for (int i = 0; i < 6; ++i) {
        eye_poly.emplace_back(shape.part(start_idx + i).x(), shape.part(start_idx + i).y());
    }

    cv::Rect bounds = cv::boundingRect(eye_poly);
    bounds &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (bounds.width < 8 || bounds.height < 4) return 0.5;

    cv::Mat mask = cv::Mat::zeros(bounds.size(), CV_8UC1);
    std::vector<cv::Point> local_poly;
    for (const auto& pt : eye_poly) {
        local_poly.emplace_back(pt.x - bounds.x, pt.y - bounds.y);
    }
    cv::fillConvexPoly(mask, local_poly, cv::Scalar(255));

    cv::Mat eye_roi = gray(bounds).clone();
    cv::GaussianBlur(eye_roi, eye_roi, cv::Size(3, 3), 0);

    std::vector<uchar> pixels;
    for (int y = 0; y < eye_roi.rows; ++y) {
        for (int x = 0; x < eye_roi.cols; ++x) {
            if (mask.at<uchar>(y, x) > 0) {
                pixels.push_back(eye_roi.at<uchar>(y, x));
            }
        }
    }
    if (pixels.empty()) return 0.5;

    std::sort(pixels.begin(), pixels.end());
    uchar dark_cutoff = pixels[pixels.size() * 3 / 10];

    double sum_x = 0.0, sum_y = 0.0, weight_sum = 0.0;
    for (int y = 0; y < eye_roi.rows; ++y) {
        for (int x = 0; x < eye_roi.cols; ++x) {
            if (mask.at<uchar>(y, x) > 0 && eye_roi.at<uchar>(y, x) <= dark_cutoff) {
                double w = static_cast<double>(dark_cutoff - eye_roi.at<uchar>(y, x) + 1);
                sum_x += x * w;
                sum_y += y * w;
                weight_sum += w;
            }
        }
    }

    if (weight_sum <= 0.0) return 0.5;

    out_pupil = cv::Point2d(bounds.x + sum_x / weight_sum, bounds.y + sum_y / weight_sum);

    cv::Point2d left_corner(shape.part(start_idx).x(), shape.part(start_idx).y());
    cv::Point2d right_corner(shape.part(start_idx + 3).x(), shape.part(start_idx + 3).y());
    cv::Point2d eye_vec = right_corner - left_corner;
    double eye_len_sq = eye_vec.dot(eye_vec);
    if (eye_len_sq < 1.0) return 0.5;

    double ratio = (out_pupil - left_corner).dot(eye_vec) / eye_len_sq;
    return std::clamp(ratio, 0.0, 1.0);
}

int main() {
    cv::VideoCapture cap(0);
    if (!cap.isOpened()) {
        std::cerr << "Error: Could not open laptop camera." << std::endl;
        return -1;
    }

    dlib::frontal_face_detector detector = dlib::get_frontal_face_detector();
    dlib::shape_predictor predictor;
    try {
        dlib::deserialize("shape_predictor_68_face_landmarks.dat") >> predictor;
    }
    catch (const std::exception& e) {
        std::cerr << "\n\nError loading shape_predictor_68_face_landmarks.dat.:" <<
            e.what() << "\nAdd shape_predictor_68_face_landmarks.dat to your build directory\n\n" << std::endl;
        return -1;
    }

    cv::Mat frame, gray, prev_gray;
    std::vector<cv::Point2f> tracked_pts;
    dlib::rectangle last_face_rect;
    double AnchorFaceCenterX = 0.0;
    double AnchorFaceWidth = 1.0;
    double last_known_asymmetry = 0.0;
    bool has_side_track = false;

    // Timers and brightness state
    double screen_timer_sec = 0.0;             // Screen-time timer
    double countdown_sec = BREAK_AND_AWAY_SEC; // Break countdown timer
    bool   is_brightness_dimmed = false;
    int    stored_brightness = getScreenBrightness();

    auto last_frame_time = std::chrono::steady_clock::now();

    while (cap.read(frame)) {
        auto current_frame_time = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(current_frame_time - last_frame_time).count();
        last_frame_time = current_frame_time;

        cv::flip(frame, frame, 1);
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);

        dlib::cv_image<dlib::bgr_pixel> cimg(frame);
        std::vector<dlib::rectangle> faces = detector(cimg);

		bool using_side_fallback = false; // false = able to detect face, true = use OpenCV optical flow tracking
        dlib::rectangle active_rect;

		// Face Detection & Tracking
        if (!faces.empty()) {
            active_rect = faces[0];
            last_face_rect = active_rect;
            has_side_track = true;
        }
        else if (has_side_track && !prev_gray.empty() && tracked_pts.size() >= 8) {
            std::vector<cv::Point2f> next_pts, back_pts;
            std::vector<uchar> status_fwd, status_bwd;
            std::vector<float> err;

            cv::calcOpticalFlowPyrLK(prev_gray, gray, tracked_pts, next_pts, status_fwd, err);
            cv::calcOpticalFlowPyrLK(gray, prev_gray, next_pts, back_pts, status_bwd, err);

            std::vector<cv::Point2f> good_prev, good_next;
            for (size_t i = 0; i < tracked_pts.size(); ++i) {
                if (status_fwd[i] && status_bwd[i] &&
                    cv::norm(tracked_pts[i] - back_pts[i]) < 3.5f) {
                    good_prev.push_back(tracked_pts[i]);
                    good_next.push_back(next_pts[i]);
                }
            }

            if (good_next.size() >= 8) {
                double dx = 0.0, dy = 0.0;
                for (size_t i = 0; i < good_next.size(); ++i) {
                    dx += (good_next[i].x - good_prev[i].x);
                    dy += (good_next[i].y - good_prev[i].y);
                }
                dx /= good_next.size();
                dy /= good_next.size();

                last_face_rect = dlib::translate_rect(
                    last_face_rect,
                    static_cast<long>(std::round(dx)),
                    static_cast<long>(std::round(dy))
                );
                active_rect = last_face_rect;
                tracked_pts = good_next;
                using_side_fallback = true;
            }
            else {
                has_side_track = false;
            }
        }

        bool looking_at_any_screen = false;
        std::string status = "NOT LOOKING AT SCREEN (NO FACE)";
        std::string reason = "NO FACE DETECTED";
        cv::Scalar color(0, 0, 255);

        if (!faces.empty() || using_side_fallback) {
            dlib::full_object_detection shape = predictor(cimg, active_rect);

            if (!using_side_fallback) {
                tracked_pts.clear();
                for (unsigned long i = 0; i < shape.num_parts(); ++i) {
                    tracked_pts.emplace_back(shape.part(i).x(), shape.part(i).y());
                }
            }

            // Left-side vs Right-side face width asymmetry
            double left_cheek_x = (shape.part(1).x() + shape.part(2).x() + shape.part(3).x()) / 3.0;
            double right_cheek_x = (shape.part(13).x() + shape.part(14).x() + shape.part(15).x()) / 3.0;
            double nose_x = shape.part(30).x();

            double left_side_w = std::max(1.0, nose_x - left_cheek_x);
            double right_side_w = std::max(1.0, right_cheek_x - nose_x);

            double side_asymmetry = (left_side_w - right_side_w) / (left_side_w + right_side_w);
            if (!using_side_fallback) {
                last_known_asymmetry = side_asymmetry;
            }
            else {
                side_asymmetry = last_known_asymmetry;
            }

            if (!using_side_fallback && std::abs(side_asymmetry) < 0.20) {
                AnchorFaceCenterX = (left_cheek_x + right_cheek_x) / 2.0;
                AnchorFaceWidth = std::max(20.0, right_cheek_x - left_cheek_x);
            }

            // Eye pupil gaze ratio
            cv::Point2d left_pupil, right_pupil;
            double left_ratio = getEyeGazeRatio(gray, shape, 36, left_pupil);
            double right_ratio = getEyeGazeRatio(gray, shape, 42, right_pupil);
            double avg_eye_offset = ((left_ratio + right_ratio) / 2.0) - 0.5;

            // Face profile horizontal shift
            double current_center_x = (active_rect.left() + active_rect.right()) / 2.0;
            double profile_shift = (current_center_x - AnchorFaceCenterX) / AnchorFaceWidth;

            bool right_side_face_visible =
                (side_asymmetry < -FACE_SIDE_THRESHOLD) ||
                (using_side_fallback && (last_known_asymmetry < -0.20 || profile_shift < -PROFILE_FLOW_THRESHOLD));

            bool left_side_face_visible =
                (side_asymmetry > FACE_SIDE_THRESHOLD) ||
                (using_side_fallback && (last_known_asymmetry > 0.20 || profile_shift > PROFILE_FLOW_THRESHOLD));
            bool eyes_looking_right = !using_side_fallback && (avg_eye_offset > EYE_GAZE_THRESHOLD);
			bool eyes_looking_left = !using_side_fallback && (avg_eye_offset < -EYE_GAZE_THRESHOLD);

            if (right_side_face_visible || eyes_looking_left) {
                looking_at_any_screen = false;
                status = "NOT LOOKING AT SCREEN";
                reason = right_side_face_visible ? "RIGHT SIDE OF FACE VISIBLE" : "EYES SHIFTED LEFT";
                color = cv::Scalar(0, 0, 255); // Red
            }
            else if (left_side_face_visible || eyes_looking_right) {
                looking_at_any_screen = true;
                status = "LOOKING AT: RIGHT MONITOR";
                reason = left_side_face_visible ? "LEFT SIDE OF FACE VISIBLE" : "EYES SHIFTED RIGHT";
                color = cv::Scalar(0, 200, 255); // Yellow-Orange
            }
            else {
                looking_at_any_screen = true;
                status = "LOOKING AT: LAPTOP SCREEN";
                reason = "CENTERED";
                color = cv::Scalar(0, 220, 0); // Green
            }

            // Draw visual overlays
            if (!using_side_fallback) {
                cv::circle(frame, left_pupil, 3, cv::Scalar(0, 255, 0), -1);
                cv::circle(frame, right_pupil, 3, cv::Scalar(0, 255, 0), -1);
            }
            for (const auto& pt : tracked_pts) {
                cv::circle(frame, pt, 2,
                    using_side_fallback ? cv::Scalar(0, 165, 255) : cv::Scalar(255, 200, 0), -1);
            }

            cv::putText(frame,
                cv::format("Side Asymmetry: %.2f | Eye Offset: %.2f", side_asymmetry, avg_eye_offset),
                cv::Point(20, 100), cv::FONT_HERSHEY_SIMPLEX, 0.55,
                cv::Scalar(200, 200, 200), 1);
        }

        // Continuous Main Timer
        // Main timer runs every frame and never stops.
        screen_timer_sec += dt;

        // Rest timer (`countdown_sec`)
        if (looking_at_any_screen) {
            // Whenever you are looking at ANY screen, countdown resets to 20.0s
            countdown_sec = BREAK_AND_AWAY_SEC;
        }
        else {
            // When NOT looking at any screen, countdown counts down
            countdown_sec = std::max(0.0, countdown_sec - dt);

			if (countdown_sec <= 0.0) { // Away / not looking at screen for 20 continuous seconds
                if (!is_brightness_dimmed) { // before reaching 20 minutes -> reset main timer
                    screen_timer_sec = 0.0;
                    countdown_sec = BREAK_AND_AWAY_SEC;
                }
                else { // during the dimming break -> restore brightness & reset main timer
                    setScreenBrightness(stored_brightness);
                    screen_timer_sec = 0.0;
                    countdown_sec = BREAK_AND_AWAY_SEC;
                    is_brightness_dimmed = false;
                }
            }
        }

        // Check if main timer reached 20 minutes to trigger dimming
        if (!is_brightness_dimmed && screen_timer_sec >= MAX_SCREEN_TIME_SEC) {
            stored_brightness = getScreenBrightness();
            setScreenBrightness(DIMMED_BRIGHTNESS);
            is_brightness_dimmed = true;
            countdown_sec = BREAK_AND_AWAY_SEC;
        }

        if (SHOW_HUD) {
            // HUD Overlay
            cv::putText(frame, status, cv::Point(20, 38),
                cv::FONT_HERSHEY_SIMPLEX, 0.8, color, 2);
            cv::putText(frame, "Mode: " + reason, cv::Point(20, 70),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(255, 255, 255), 2);

            std::string timer_text = "Screen Timer: " + formatTimeMMSS(screen_timer_sec) +
                " / " + formatTimeMMSS(MAX_SCREEN_TIME_SEC);
            cv::putText(frame, timer_text, cv::Point(20, 132),
                cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 255), 2);

            if (!is_brightness_dimmed) {
                cv::Scalar away_color = looking_at_any_screen ? cv::Scalar(180, 180, 180)
                    : cv::Scalar(0, 140, 255);
                cv::putText(frame, cv::format("Away Countdown: %.1fs", countdown_sec),
                    cv::Point(20, 162), cv::FONT_HERSHEY_SIMPLEX, 0.6,
                    away_color, 2);
            }
            else {
                cv::Scalar break_color = looking_at_any_screen ? cv::Scalar(0, 0, 255)
                    : cv::Scalar(0, 255, 0);
                std::string break_msg = looking_at_any_screen ?
                    cv::format("BREAK PAUSED! Look away to finish (%.1fs)", countdown_sec) :
                    cv::format("Break Restoring in: %.1fs", countdown_sec);
                cv::putText(frame, break_msg, cv::Point(20, 195),
                    cv::FONT_HERSHEY_SIMPLEX, 0.55, break_color, 2);
            }

            cv::imshow("Break Reminder", frame);
            
			// Exit if the user presses 'Esc' or closes the window
            if (cv::waitKey(1) == 27 || cv::getWindowProperty("Break Reminder", cv::WND_PROP_VISIBLE) < 1) {
                break;
            }
        }

        prev_gray = gray.clone();
    }

    // Restore brightness if the user exits while the screen is dimmed
    if (is_brightness_dimmed) {
        setScreenBrightness(stored_brightness);
    }

    cap.release();
    cv::destroyAllWindows();
    return 0;
}
# Mix Doctor (Bản 1: đo và gợi ý)

Plugin VST3 đặt trên **master bus** trong FL Studio. Bản này **không thay đổi âm thanh**, chỉ phân tích bản mix và đưa ra gợi ý:
LUFS (momentary / short-term / integrated), peak, clipping, PLR, tương quan pha L/R, cân bằng trái/phải,
stereo ở dải trầm, cân bằng 7 dải tần, danh sách lỗi và cách xử lý.

## Build ra file .vst3 (không cần cài Visual Studio)
1. Tạo repo mới trên GitHub, upload toàn bộ thư mục này (giữ nguyên `.github/workflows/build.yml`).
2. Vào tab **Actions**, chờ workflow "Build VST3 (Windows)" chạy xong (khoảng 10 phút lần đầu).
3. Mở lần chạy đó, tải artifact **MixDoctor-VST3-Windows**, giải nén.
4. Chép thư mục `Mix Doctor.vst3` vào `C:\Program Files\Common Files\VST3\`.
5. FL Studio: Options > Manage plugins > Find installed plugins (Verify plugins). Gắn **Mix Doctor** vào slot cuối của Master.

## Build trên máy (tuỳ chọn)
Cần Visual Studio 2022 (workload C++) và CMake:
    cmake -B build
    cmake --build build --config Release --target MixDoctor_VST3

## Lưu ý
- Các ngưỡng cảnh báo trong `Source/MixAnalysis.h` là heuristic cho mix trung tính, hãy chỉnh theo thể loại của bạn.
- Bấm "Đặt lại" để đo lại từ đầu (xoá Integrated LUFS, peak hold, bộ đếm clipping).

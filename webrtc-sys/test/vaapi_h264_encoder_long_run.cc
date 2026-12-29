/*
 * Added by SIDHEN, 2026-12-29. Encodes pictures from standard input with the
 * VA-API H.264 encoder wrapper and writes the stream to a file, to be decoded
 * and compared with the source. A fault that builds up between two key pictures
 * only shows in a run much longer than 256 pictures, so nobody saw one while a
 * key picture came every five seconds. Needs a machine with VA-API H.264
 * encoding. The fourth number is the seconds between two key pictures: with 5, as
 * upstream has it, the same source shows what the picture was like before.
 * Built like vaapi_h264_encoder_lifecycle_test.cc, without --wrap.
 *
 *   ffmpeg -stream_loop -1 -i clip.mp4 -vf fps=24,scale=1280:1408 \
 *       -pix_fmt yuv420p -f rawvideo -frames:v 2000 source.yuv
 *   ./vaapi_h264_encoder_long_run 1280 1408 24 600 out.h264 < source.yuv
 *   ffmpeg -i out.h264 -f rawvideo -s 1280x1408 -pix_fmt yuv420p \
 *       -i source.yuv -lavfi psnr=stats_file=psnr.txt -f null -
 */

#include <va/va.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "vaapi_h264_encoder_wrapper.h"

int main(int argc, char** argv) {
  if (argc < 6) {
    std::fprintf(stderr, "usage: %s width height fps key_seconds out.h264 [second=kbps|second=key ...] < source.yuv\n",
                 argv[0]);
    return EXIT_FAILURE;
  }
  const int width = std::atoi(argv[1]);
  const int height = std::atoi(argv[2]);
  const int fps = std::atoi(argv[3]);
  const int key_interval = fps * std::atoi(argv[4]);
  std::FILE* out = std::fopen(argv[5], "wb");
  if (!out) {
    std::perror(argv[5]);
    return EXIT_FAILURE;
  }

  livekit_ffi::VaapiH264EncoderWrapper encoder;
  // As VAAPIH264EncoderWrapper::InitEncode() passes them.
  if (!encoder.Initialize(width, height, /*bitrate=*/300 * 1000,
                          key_interval, key_interval,
                          /*ip_period=*/1, fps,
                          VAProfileH264ConstrainedBaseline, VA_RC_CBR)) {
    std::fprintf(stderr, "Initialize() failed\n");
    return EXIT_FAILURE;
  }

  const size_t luma = static_cast<size_t>(width) * height;
  std::vector<uint8_t> picture(luma * 3 / 2);
  std::vector<uint8_t> output;
  int count = 0;
  size_t bytes = 0;
  while (std::fread(picture.data(), 1, picture.size(), stdin) ==
         picture.size()) {
    // What happens at which second. Without any: the estimate as a call has it,
    // low at first, then the limit, with a dip.
    bool force_key = false;
    for (int i = 6; i < argc; ++i) {
      const char* equals = std::strchr(argv[i], '=');
      if (!equals || static_cast<int>(std::atof(argv[i]) * fps + 0.5) != count)
        continue;
      if (std::strcmp(equals + 1, "key") == 0)
        force_key = true;
      else
        encoder.UpdateRates(fps, std::atoi(equals + 1) * 1000);
    }
    if (argc == 6) {
      const int second = count / fps;
      encoder.UpdateRates(fps, second < 2                    ? 300 * 1000
                               : second >= 30 && second < 32 ? 1000 * 1000
                                                             : 3000 * 1000);
    }
    // As VAAPIH264EncoderWrapper::Encode() asks. NO_RATE_KEYS leaves it out.
    static const bool ask = std::getenv("NO_RATE_KEYS") == nullptr;
    if (encoder.NeedsKeyPictureForBitrate() && ask) {
      std::fprintf(stderr, "key picture for the bitrate at %d\n", count);
      force_key = true;
    }
    output.clear();
    if (!encoder.Encode(VA_FOURCC_I420, picture.data(), picture.data() + luma,
                        picture.data() + luma * 5 / 4, force_key,
                        output) ||
        output.empty()) {
      std::fprintf(stderr, "picture %d was not encoded\n", count);
      return EXIT_FAILURE;
    }
    std::fwrite(output.data(), 1, output.size(), out);
    std::printf("%d %zu\n", count, output.size());
    bytes += output.size();
    ++count;
  }
  std::fclose(out);
  std::fprintf(stderr, "%d pictures, %.0f kbit/s\n", count,
               count ? bytes * 8.0 * fps / count / 1000 : 0.0);
  return count ? EXIT_SUCCESS : EXIT_FAILURE;
}

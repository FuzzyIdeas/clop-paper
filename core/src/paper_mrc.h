// Mixed raster content: one image becomes a low-resolution background, a 1-bit mask of the ink
// with a low-resolution ink colour layer behind it, and JPEG patches of the original wherever
// that model can't explain the image.
//
// The encoder checks its own work: it rebuilds the image from the layers and compares it with
// the original, tile by tile. A tile whose difference is more than noise (a photo, a faint
// mark, ink that isn't one colour) is kept as a patch of the original at the quality the plain
// path would use. So every part of the result is either original pixels or a reconstruction
// that was compared with them.
//
// This file knows nothing about PDF: pixels in, layers out.

#ifndef FPDFSDK_PAPER_MRC_H_
#define FPDFSDK_PAPER_MRC_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace paper_mrc {

struct Params {
  // Resolution of the image as it is drawn on the page.
  double dpi = 300.0;
  // The resolution the plain path would downsample this image to (never above `dpi`), and the
  // JPEG quality it would use. Patches get exactly that treatment.
  double plain_dpi = 300.0;
  int plain_quality = 70;
  int plain_subsample = 0;
  int background_quality = 40;
  int ink_quality = 50;
  // Above this share of the image in patches, the result would be a patchwork of two
  // renditions, and the caller should use the plain path.
  double max_patch_share = 0.20;
};

struct Codec {
  // JPEG-encodes w x h pixels with `channels` (1 or 3) interleaved components. When `decoded`
  // isn't null it receives the pixels a decoder gets back, so the checks run on what the file
  // will really show.
  std::function<bool(const uint8_t* px, int w, int h, int channels, int quality,
                     int subsample, std::vector<uint8_t>* jpeg,
                     std::vector<uint8_t>* decoded)>
      jpeg;
  // Encodes a 1-bit image, rows padded to bytes, most significant bit first, 1 = ink, as a
  // JBIG2 generic region for a PDF stream.
  std::function<bool(const uint8_t* bits, int w, int h, int stride,
                     std::vector<uint8_t>* jbig2)>
      jbig2;
};

// A rectangle of the image that is shown from the patch atlas. Coordinates are in pixels of
// the original image and may be fractional when patches are stored at a lower resolution.
struct Patch {
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  // Where the same rectangle starts in the atlas, in atlas pixels, and the strip that holds it.
  int atlas_x = 0, atlas_y = 0;
  int strip = 0;
};

struct Result {
  // False: the layers don't pay off or don't fit this image, use the plain path.
  bool ok = false;
  int channels = 0;

  // Background. It covers background_w * background_step by background_h * background_step
  // pixels of the original, anchored at the top left, which can reach past the right and
  // bottom edges.
  std::vector<uint8_t> background_jpeg;
  int background_w = 0, background_h = 0, background_step = 0;

  // Ink colour layer, same convention, and the mask that it shows through. The mask covers
  // exactly the extent of the ink colour layer, at mask_scale mask pixels per original pixel.
  std::vector<uint8_t> ink_jpeg;
  int ink_w = 0, ink_h = 0, ink_step = 0;
  std::vector<uint8_t> mask_jbig2;
  int mask_w = 0, mask_h = 0, mask_scale = 1;

  // Patches. The atlas is stored as strips, each a JPEG as wide as the atlas, cut between the
  // rows that the rectangles are packed in. Some viewers decode and scale the whole image for
  // every piece they draw of it, so a page with many patches in one image would be slow to
  // draw. atlas_scale is atlas pixels per original pixel (1 or less).
  struct Strip {
    std::vector<uint8_t> jpeg;
    // Rows [y, y + h) of the atlas.
    int y = 0, h = 0;
  };
  std::vector<Strip> atlas_strips;
  int atlas_w = 0, atlas_h = 0;
  double atlas_scale = 1.0;
  std::vector<Patch> patches;

  double patch_share = 0.0;
  size_t total_bytes = 0;
};

// Averages w x h pixels of `channels` interleaved bytes, without row padding, down to dw x dh.
// It is how patches get to the resolution of the plain path, and the caller uses it to see
// what the plain path would make of the same image.
std::vector<uint8_t> Downscale(const uint8_t* px, int w, int h, int channels, int dw, int dh);

// px: h rows of w pixels, `channels` (1 = gray, 3 = RGB) interleaved bytes, `stride` bytes per
// row. Safe to call from several threads at once, each with its own buffers.
Result Encode(const uint8_t* px, int w, int h, int stride, int channels,
              const Params& params, const Codec& codec);

}  // namespace paper_mrc

#endif  // FPDFSDK_PAPER_MRC_H_

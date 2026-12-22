#ifndef FPDFSDK_CLOP_PAPER_CONTENT_STREAM_H_
#define FPDFSDK_CLOP_PAPER_CONTENT_STREAM_H_

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace paper_cs {

inline bool IsWhitespace(uint8_t c) {
  return c == 0x00 || c == 0x09 || c == 0x0A || c == 0x0C || c == 0x0D ||
         c == 0x20;
}
inline bool IsDelimiter(uint8_t c) {
  return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' ||
         c == ']' || c == '{' || c == '}' || c == '/' || c == '%';
}

enum class TokenType : uint8_t {
  kNumber,
  kName,
  kLitString,
  kHexString,
  kArrayOpen,
  kArrayClose,
  kDictOpen,
  kDictClose,
  kBraceOpen,
  kBraceClose,
  kKeyword,
};

struct Token {
  TokenType type;
  size_t begin;
  size_t end;
};

class Lexer {
 public:
  Lexer(const uint8_t* data, size_t size) : data_(data), size_(size) {}

  bool Next(Token* tok);
  bool ok() const { return ok_; }
  size_t pos() const { return pos_; }
  void set_pos(size_t p) { pos_ = p; }
  const uint8_t* data() const { return data_; }
  size_t size() const { return size_; }
  std::string_view Text(const Token& t) const {
    return std::string_view(reinterpret_cast<const char*>(data_) + t.begin,
                            t.end - t.begin);
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t pos_ = 0;
  bool ok_ = true;
};

bool IsNumberText(std::string_view tok);

std::string CanonicalNumber(std::string_view tok);

std::string RoundNumber(std::string_view tok,
                        int sig_digits,
                        int min_decimals,
                        int max_decimals);

double ParseNumber(std::string_view tok);

std::string FormatDouble(double v);

struct CompactOptions {

  int precision = 0;

  const std::map<std::string, int, std::less<>>* device_spaces = nullptr;

  int convert_ncomp = 0;

  std::function<void(int n_in, const double* in, double* out)> convert;

  int* converted = nullptr;
};

bool CompactContent(const uint8_t* data,
                    size_t size,
                    const CompactOptions& opts,
                    std::string* out);

struct DoPatch {
  std::string name;
  int occurrence = 0;
  std::string new_name;
  bool has_matrix = false;
  double m[6] = {1, 0, 0, 1, 0, 0};
};

struct PatchResult {
  std::string content;

  std::map<std::string, int, std::less<>> uses;
  int applied = 0;
};

bool PatchDoSites(const uint8_t* data,
                  size_t size,
                  const std::vector<DoPatch>& patches,
                  PatchResult* result);

struct DoEvent {
  std::string_view name;
  int occurrence;
  double ctm[6];
  bool in_text;
};
bool WalkDoOperators(const uint8_t* data,
                     size_t size,
                     const std::function<void(const DoEvent&)>& on_do,
                     bool* has_inline_image);

// zlib-format stream. From level 9 up it is libdeflate's near-optimal parser, below that zlib.
bool Deflate(const uint8_t* in, size_t size, int level,
             std::vector<uint8_t>* out);

// zlib itself, at `level`.
bool DeflateZlib(const uint8_t* in, size_t size, int level,
                 std::vector<uint8_t>* out);

// From this size a stream is packed with libdeflate in chunks, on `threads` threads.
inline constexpr size_t kChunkedDeflateFrom = 8u * 1024 * 1024;

// The smallest stream the engine can make: libdeflate, in chunks from kChunkedDeflateFrom.
// The result doesn't depend on `threads`.
bool DeflateSmallest(const uint8_t* in, size_t size, int threads,
                     std::vector<uint8_t>* out);

// PNG predictors for rows of `columns` pixels with `colors` 8-bit samples each. Every row gets
// the filter (none, Sub, Up, Average or Paeth) whose output has the smallest sum of absolute
// values, which is PNG's usual rule, and starts with that filter's number: the layout of a
// Flate stream with /Predictor 15. False when `size` isn't a whole number of rows.
bool PngPredict(const uint8_t* in, size_t size, int columns, int colors, int threads,
                std::vector<uint8_t>* out);

// Whether the rows from PngPredict pack at least 2% smaller than the rows as they are, from a
// quick trial at libdeflate's level 1 on up to 8 MB of both, taken in bands over the image.
bool PredictedPacksSmaller(const uint8_t* predicted, const uint8_t* plain, size_t row_bytes,
                           size_t rows);

// Whether packing `data` again is likely to beat `packed`, the zlib stream it was decoded
// from: the first 256 KB are packed anew and compared with the bytes they take in `packed`.
// A stream that libdeflate already packed isn't worth a second pass, and a stream from zlib
// at its top level usually is. Streams up to 256 KB always are: the test would be the work.
bool WorthRepacking(const uint8_t* packed, size_t packed_size, const uint8_t* data,
                    size_t size);

bool Reflate(const uint8_t* in, size_t size, int level,
             std::vector<uint8_t>* out);

bool DeflateParallel(const uint8_t* in, size_t size, int level, int threads,
                     std::vector<uint8_t>* out);

bool Inflate(const uint8_t* in, size_t size, size_t max_out,
             std::vector<uint8_t>* out);

int ZlibHeaderLevel(const uint8_t* in, size_t size);

int ResolveThreadCount(int requested);

void ParallelFor(size_t n, int threads, const std::function<void(size_t)>& fn);

}

#endif

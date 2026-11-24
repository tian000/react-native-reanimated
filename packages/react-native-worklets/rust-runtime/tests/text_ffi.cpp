// Differential test of the actual C++ flag-off and flag-on adapters.
// Reproduce from packages/react-native-worklets (do not define NDEBUG):
// clang-format off
/*
cargo +1.93.0 build --manifest-path rust-runtime/Cargo.toml --release --locked --target-dir /tmp/worklets-rust-ffi-target
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -Wpedantic -I Common/cpp -I rust-runtime/include -DWORKLETS_RUST_PROTOTYPE=0 -Dworklets=baseline_worklets -c Common/cpp/worklets/Networking/TextDecoding.cpp -o /tmp/worklets-text-cpp.o
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -Wpedantic -I Common/cpp -I rust-runtime/include -DWORKLETS_RUST_PROTOTYPE=1 -c Common/cpp/worklets/Networking/TextDecoding.cpp -o /tmp/worklets-text-rust.o
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -Wpedantic -I Common/cpp rust-runtime/tests/text_ffi.cpp /tmp/worklets-text-cpp.o /tmp/worklets-text-rust.o /tmp/worklets-rust-ffi-target/release/libworklets_rust_runtime.a -o /tmp/worklets-text-ffi
/tmp/worklets-text-ffi
cargo +1.93.0 test --manifest-path rust-runtime/Cargo.toml --release --locked --test text --target-dir /tmp/worklets-rust-ffi-target
*/
// clang-format on
#include <worklets/Networking/TextDecoding.h>
#include <cassert>
#include <clocale>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
namespace baseline_worklets::text {
std::string normalizeEncodingLabel(std::string);
bool isUtf8Label(const std::string &);
bool isWindows1252Label(const std::string &);
std::string decodeUtf8(const uint8_t *, size_t);
std::string decodeUtf16(const uint8_t *, size_t, bool);
std::string decodeWindows1252(const uint8_t *, size_t);
std::string toValidUtf8(const std::string &);
} // namespace baseline_worklets::text
namespace cpp = baseline_worklets::text;
namespace rust = worklets::text;
size_t comparisons = 0;
void check(const std::vector<uint8_t> &bytes) {
  const auto *data = bytes.data();
  const auto size = bytes.size();
  assert(cpp::decodeUtf8(data, size) == rust::decodeUtf8(data, size));
  assert(cpp::decodeUtf16(data, size, true) == rust::decodeUtf16(data, size, true));
  assert(cpp::decodeUtf16(data, size, false) == rust::decodeUtf16(data, size, false));
  assert(cpp::decodeWindows1252(data, size) == rust::decodeWindows1252(data, size));
  const std::string str(bytes.begin(), bytes.end());
  assert(cpp::toValidUtf8(str) == rust::toValidUtf8(str));
  assert(cpp::normalizeEncodingLabel(str) == rust::normalizeEncodingLabel(str));
  assert(cpp::isUtf8Label(str) == rust::isUtf8Label(str));
  assert(cpp::isWindows1252Label(str) == rust::isWindows1252Label(str));
  comparisons += 8;
}
int main() {
  check({});
  for (unsigned a = 0; a < 256; ++a) {
    check({static_cast<uint8_t>(a)});
    for (unsigned b = 0; b < 256; ++b) {
      check({static_cast<uint8_t>(a), static_cast<uint8_t>(b)});
    }
  }
  // Every UTF16 code unit followed by dangling byte, both endiannesses covered.
  for (unsigned a = 0; a < 65536; ++a) {
    check({static_cast<uint8_t>(a >> 8), static_cast<uint8_t>(a), 0xff});
  }
  uint64_t state = UINT64_C(0x8bc1ef07ab129);
  auto next = [&]() {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  };
  for (size_t i = 0; i < 20000; ++i) {
    std::vector<uint8_t> bytes(next() % 257);
    for (auto &byte : bytes) {
      byte = static_cast<uint8_t>(next());
    }
    check(bytes);
  }
  for (const auto &bytes : std::vector<std::vector<uint8_t>>{
           {0xef, 0xbb, 0xbf, 0},
           {0xff, 0xfe, 0, 0xd8, 1},
           {0xfe, 0xff, 0xd8, 0, 1},
           {0xf0, 0x90, 0x80},
           {0xed, 0xa0, 0x80},
           {0xf4, 0x90, 0x80, 0x80},
           {0x3d, 0xd8, 0, 0xde},
           {0xd8, 0x3d, 0xde, 0},
           {0, 0xd8, 0, 0xd8, 1}}) {
    check(bytes);
  }
  for (const std::string label :
       {"",
        "utf-8",
        "utf8",
        "unicode-1-1-utf-8",
        "unicode11utf8",
        "unicode20utf8",
        "x-unicode20utf8",
        "ansi_x3.4-1968",
        "ascii",
        "cp1252",
        "cp819",
        "csisolatin1",
        "ibm819",
        "iso-8859-1",
        "iso-ir-100",
        "iso8859-1",
        "iso88591",
        "iso_8859-1",
        "iso_8859-1:1987",
        "l1",
        "latin1",
        "us-ascii",
        "windows-1252",
        "x-cp1252",
        "UTF-8",
        " \tLATIN1\r\n",
        "utf-16le",
        "bogus"}) {
    check(std::vector<uint8_t>(label.begin(), label.end()));
  }
  for (const char *locale : {"C", "en_US.UTF-8"}) {
    if (!std::setlocale(LC_CTYPE, locale)) {
      continue;
    }
    for (unsigned a = 0; a < 256; ++a) {
      check({9, static_cast<uint8_t>(a), 32});
    }
  }
  std::vector<uint8_t> large(1024 * 1024, 'a');
  large.back() = 0xf0;
  check(large);
  std::cout << "Text differential PASS: " << comparisons << " comparisons\n";
}

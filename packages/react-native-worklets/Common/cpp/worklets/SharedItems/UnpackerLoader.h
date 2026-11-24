#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/Tools/ScriptBuffer.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace worklets {

struct CodeUnpacker {
  std::string code;
  std::string location;
  std::string sourceMap;
};

struct BytecodeUnpacker {
  std::vector<uint8_t> bytecode;
};

class UnpackerLoader {
 public:
  void loadCodeUnpackers(std::array<CodeUnpacker, 6> unpackers, bool isDev) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    std::vector<std::string> fields;
    fields.reserve(18);
    for (const auto &unpacker : unpackers) {
      fields.push_back(unpacker.code);
      fields.push_back(unpacker.location);
      fields.push_back(unpacker.sourceMap);
    }
    codeUnpackers_ = RustValue(1, isDev ? 1 : 0, fields);
#else
    codeUnpackers_ = std::move(unpackers);
    isDev_ = isDev;
#endif
  }

  void loadBytecodeUnpackers(std::array<BytecodeUnpacker, 6> unpackers) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    std::vector<std::string> fields;
    fields.reserve(6);
    for (const auto &unpacker : unpackers) {
      fields.emplace_back(unpacker.bytecode.begin(), unpacker.bytecode.end());
    }
    bytecodeUnpackers_ = RustValue(1, 0, fields);
#else
    bytecodeUnpackers_ = std::move(unpackers);
#endif
  }

  void installUnpackers(facebook::jsi::Runtime &rt) const {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    rt.global().setProperty(rt, "__DEV__", codeUnpackers_.bits() != 0);
    if (codeUnpackers_.kind() != 0) {
      for (size_t i = 0; i < 6; ++i) {
        installUnpacker(
            rt,
            CodeUnpacker{
                *codeUnpackers_.text(i * 3), *codeUnpackers_.text(i * 3 + 1), *codeUnpackers_.text(i * 3 + 2)});
      }
    } else if (bytecodeUnpackers_.kind() != 0) {
      for (size_t i = 0; i < 6; ++i) {
        const auto bytes = *bytecodeUnpackers_.text(i);
        installUnpacker(rt, BytecodeUnpacker{std::vector<uint8_t>(bytes.begin(), bytes.end())});
      }
    } else {
      throw std::runtime_error("[Worklets] UnpackerLoader tried to install unpackers but they were not loaded.");
    }
#else
    rt.global().setProperty(rt, "__DEV__", isDev_);
    if (codeUnpackers_) {
      for (const auto &unpacker : *codeUnpackers_) {
        installUnpacker(rt, unpacker);
      }
    } else if (bytecodeUnpackers_) {
      for (const auto &unpacker : *bytecodeUnpackers_) {
        installUnpacker(rt, unpacker);
      }
    } else {
      throw std::runtime_error("[Worklets] UnpackerLoader tried to install unpackers but they were not loaded.");
    }
#endif
  }

 private:
  static void installUnpacker(facebook::jsi::Runtime &rt, const CodeUnpacker &unpacker) {
#ifndef NDEBUG
    if (!unpacker.sourceMap.empty()) {
      rt.global()
          .getPropertyAsFunction(rt, "evalWithSourceMap")
          .call(rt, unpacker.code, unpacker.location, unpacker.sourceMap)
          .getObject(rt)
          .getFunction(rt)
          .call(rt);
      return;
    }
#endif // NDEBUG
    rt.evaluateJavaScript(std::make_shared<facebook::jsi::StringBuffer>(unpacker.code), unpacker.location)
        .getObject(rt)
        .getFunction(rt)
        .call(rt);
  }

  static void installUnpacker(facebook::jsi::Runtime &rt, const BytecodeUnpacker &unpacker) {
    auto buffer = std::make_shared<BytecodeBuffer>(unpacker.bytecode);
    rt.evaluateJavaScript(buffer, "").getObject(rt).getFunction(rt).call(rt);
  }

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Only Rust handles persist: loaded flags, dev flag and all code/bytecode
  // snapshots live in Rust. Evaluation and JSI buffers remain engine bridges.
  RustValue codeUnpackers_;
  RustValue bytecodeUnpackers_;
#else
  std::optional<std::array<CodeUnpacker, 6>> codeUnpackers_;
  std::optional<std::array<BytecodeUnpacker, 6>> bytecodeUnpackers_;
  bool isDev_ = false;
#endif
};

} // namespace worklets

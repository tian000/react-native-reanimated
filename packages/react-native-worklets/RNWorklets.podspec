require "json"
require_relative './scripts/worklets_utils'

package = JSON.parse(File.read(File.join(__dir__, "package.json")))
worklets_config = WorkletsUtils.find_config()
WorkletsUtils.assert_minimal_react_native_version(worklets_config)

ios_min_version = min_ios_version_supported
macos_min_version = defined?(min_macos_version_supported) ? min_macos_version_supported : '10.14'

# Directory in which data for further processing for clangd will be stored.
compilation_metadata_dir = "CompilationDatabase"
# We want generate the metadata only within the monorepo of Reanimated.
compilation_metadata_generation_flag = worklets_config[:is_reanimated_example_app] ? "-gen-cdb-fragment-path #{compilation_metadata_dir}" : ''


feature_flags = worklets_config[:feature_flags_flag]
version_flag = "-DWORKLETS_VERSION=#{package['version']}"
worklets_profiling_flag = ENV['IS_WORKLETS_PROFILING'] ? '-DWORKLETS_PROFILING' : ''
hermes_v1_flag = ENV['RCT_HERMES_V1_ENABLED'] == '1' ? '-DHERMES_V1_ENABLED' : ''
deprecation_flag = worklets_config[:is_reanimated_example_app] ? '-Werror=deprecated-declarations' : ''
rust_prototype = ENV['WORKLETS_RUST_PROTOTYPE'] == '1'
cpp_o3 = ENV.fetch('WORKLETS_CPP_O3', '0')
raise '[Worklets] WORKLETS_CPP_O3 must be 0 or 1' unless ['0', '1'].include?(cpp_o3)

# React Native doesn't expose these flags, but not having them
# can lead to runtime errors due to ABI mismatches.
# There's also
#   HERMESVM_PROFILER_OPCODE
#   HERMESVM_PROFILER_BB
# which shouldn't be defined in standard setups.
hermes_debug_hidden_flags = 'HERMES_ENABLE_DEBUGGER=1'

Pod::Spec.new do |s|
  s.name         = "RNWorklets"
  s.version      = package["version"]
  s.summary      = package["description"]
  s.homepage     = "https://github.com/software-mansion/react-native-reanimated"
  s.license      = package["license"]
  s.authors      = { "author" => "author@domain.com" }
  s.platforms    = { :ios => ios_min_version, :tvos => ios_min_version, :osx => macos_min_version, :visionos => "1.0" }
  s.source       = { :git => "https://github.com/software-mansion/react-native-reanimated.git", :tag => "#{s.version}" }

  s.header_dir = "worklets"
  s.resource_bundles = { 'RNWorklets_privacy' => 'apple/PrivacyInfo.xcprivacy' }

  s.subspec "common" do |ss|
    ss.source_files = "Common/cpp/worklets/**/*.{cpp,h}"
    ss.public_header_files = "Common/cpp/worklets/**/*.h"
    ss.header_mappings_dir = "Common/cpp/worklets"
  end

  s.subspec "apple" do |ss|
    ss.source_files = "apple/worklets/**/*.{mm,h,m}"
    ss.public_header_files = "apple/worklets/**/*.h"
    ss.header_mappings_dir = "apple/worklets"
  end

  # Use install_modules_dependencies helper to install the dependencies.
  # See https://github.com/facebook/react-native/blob/c925872e72d2422be46670777bfa2111e13c9e4c/packages/react-native/scripts/cocoapods/new_architecture.rb#L71.
  install_modules_dependencies(s)

  s.dependency 'React-jsi'
  s.dependency 'React-hermes'
  pod_target_xcconfig = {
    "USE_HEADERMAP" => "YES",
    "DEFINES_MODULE" => "YES",
    "HEADER_SEARCH_PATHS" => [
      '"$(PODS_TARGET_SRCROOT)/ReactCommon"',
      '"$(PODS_TARGET_SRCROOT)"',
      '"$(PODS_ROOT)/RCT-Folly"',
      '"$(PODS_ROOT)/boost"',
      '"$(PODS_ROOT)/boost-for-react-native"',
      '"$(PODS_ROOT)/DoubleConversion"',
      '"$(PODS_ROOT)/Headers/Private/React-Core"',
      '"$(PODS_ROOT)/Headers/Private/Yoga"',
      '"$(PODS_CONFIGURATION_BUILD_DIR)/React-utils/React_utils.framework/Headers/react/utils/platform/ios"',
    ].join(' '),
    "FRAMEWORK_SEARCH_PATHS" => '"${PODS_CONFIGURATION_BUILD_DIR}/React-hermes"',
    "CLANG_CXX_LANGUAGE_STANDARD" => "c++20",
    "GCC_PREPROCESSOR_DEFINITIONS[config=*Debug*]" => "$(inherited) RN_ALLOW_FRAMEWORKS=1 #{hermes_debug_hidden_flags}",
    "GCC_PREPROCESSOR_DEFINITIONS[config=*Release*]" => "$(inherited) RN_ALLOW_FRAMEWORKS=1",
    "OTHER_CFLAGS" => "$(inherited) #{feature_flags} #{version_flag} #{compilation_metadata_generation_flag} #{worklets_profiling_flag} #{hermes_v1_flag}",
  }
  s.compiler_flags = deprecation_flag
  s.xcconfig = {
    "HEADER_SEARCH_PATHS" => [
      '"$(PODS_ROOT)/boost"',
      '"$(PODS_ROOT)/boost-for-react-native"',
      '"$(PODS_ROOT)/glog"',
      '"$(PODS_ROOT)/RCT-Folly"',
      '"$(PODS_ROOT)/Headers/Public/React-hermes"',
      '"$(PODS_ROOT)/Headers/Public/hermes-engine"',
      # for static frameworks
      "\"$(PODS_ROOT)/#{worklets_config[:react_native_common_dir]}\"",
      "\"$(PODS_ROOT)/#{worklets_config[:react_native_common_dir]}/jsitooling\"",
    ].join(' '),
  }

  # This prototype supports CocoaPods iOS builds only; SwiftPM is unchanged.
  # Select at pod-install time: WORKLETS_RUST_PROTOTYPE=1 bundle exec pod install.
  # Rust uses release even when the surrounding C++ configuration is Debug.
  if rust_prototype
    rust_output_dir = '$(PODS_CONFIGURATION_BUILD_DIR)/RNWorkletsRust'
    s.preserve_paths = ['rust-runtime/**/*', 'scripts/build-rust-runtime.sh']
    pod_target_xcconfig.merge!({
      'OTHER_CFLAGS' => "#{pod_target_xcconfig['OTHER_CFLAGS']} -DWORKLETS_RUST_PROTOTYPE=1",
      'HEADER_SEARCH_PATHS' => "#{pod_target_xcconfig['HEADER_SEARCH_PATHS']} \"$(PODS_TARGET_SRCROOT)/rust-runtime/include\"",
      'LIBRARY_SEARCH_PATHS' => "$(inherited) \"#{rust_output_dir}\"",
      # Cargo reads the toolchain/sysroot and writes incremental build artifacts.
      'ENABLE_USER_SCRIPT_SANDBOXING' => 'NO',
    })
    # The pod target's before-compile phase completes before dependent targets
    # link. Propagate the archive's search path for static pods as well as link
    # it into dynamic frameworks through CocoaPods' normal library handling.
    s.libraries = ['worklets_rust_runtime', 'iconv', 'resolv']
    s.user_target_xcconfig = {
      'LIBRARY_SEARCH_PATHS' => "$(inherited) \"#{rust_output_dir}\"",
    }
    s.script_phase = {
      :name => 'Build Worklets Rust runtime',
      :execution_position => :before_compile,
      :shell_path => '/bin/bash',
      :always_out_of_date => '1',
      :input_files => [
        '$(PODS_TARGET_SRCROOT)/scripts/build-rust-runtime.sh',
        '$(PODS_TARGET_SRCROOT)/rust-runtime/Cargo.toml',
        '$(PODS_TARGET_SRCROOT)/rust-runtime/Cargo.lock',
      ],
      :output_files => ["#{rust_output_dir}/libworklets_rust_runtime.a"],
      :script => <<-'SCRIPT',
set -euo pipefail
case "${PLATFORM_NAME}" in
  iphoneos|iphonesimulator) ;;
  *) echo "[Worklets Rust] Only CocoaPods iOS device/simulator builds are supported." >&2; exit 1 ;;
esac
if [[ -z "${ARCHS:-}" ]]; then
  echo "[Worklets Rust] Xcode did not supply ARCHS." >&2
  exit 1
fi
output_dir="${PODS_CONFIGURATION_BUILD_DIR}/RNWorkletsRust"
archives=()
for arch in ${ARCHS}; do
  /bin/bash "${PODS_TARGET_SRCROOT}/scripts/build-rust-runtime.sh" \
    --platform ios --sdk "${PLATFORM_NAME}" --arch "$arch" \
    --output-dir "$output_dir/$arch"
  archives+=("$output_dir/$arch/libworklets_rust_runtime.a")
done
xcrun lipo -create "${archives[@]}" -output "$output_dir/libworklets_rust_runtime.a.tmp"
mv -f "$output_dir/libworklets_rust_runtime.a.tmp" "$output_dir/libworklets_rust_runtime.a"
SCRIPT
    }
  end
  if cpp_o3 == '1'
    pod_target_xcconfig['WORKLETS_CPP_EXPERIMENT_FLAGS[config=*Release*]'] = '-O3'
    inherited_cpp = pod_target_xcconfig.fetch('OTHER_CPLUSPLUSFLAGS', '$(inherited)')
    pod_target_xcconfig['OTHER_CPLUSPLUSFLAGS'] = "#{inherited_cpp} $(WORKLETS_CPP_EXPERIMENT_FLAGS)"
  end
  s.pod_target_xcconfig = pod_target_xcconfig
  
end

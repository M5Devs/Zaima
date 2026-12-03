#include "zaima/zaima.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

void print_usage(std::FILE* stream) {
  std::fprintf(stream, "zaima-cli - Zaima core front end\n"
                       "\n"
                       "Usage: zaima-cli [option]\n"
                       "\n"
                       "Options:\n"
                       "  -h, --help     Show this help text\n"
                       "  -v, --version  Print the Zaima version\n"
                       "  -i, --info     Print detected host capabilities\n");
}

void print_version() {
  std::printf("zaima-cli %s\n", zaima_get_version());
}

int print_info() {
  ZaimaSystemCaps caps{};
  const ZaimaStatus status = zaima_get_system_caps(&caps);
  if (status != ZAIMA_OK) {
    std::fprintf(stderr, "zaima-cli: cannot read system capabilities: %s\n",
                 zaima_status_string(status));
    return kExitFailure;
  }

  std::printf("Zaima %s\n", zaima_get_version());
  std::printf("OS:                %s\n", caps.os_name);
  std::printf("Architecture:      %s\n", caps.arch_name);
  std::printf("Logical CPU cores: %" PRIu32 "\n", caps.cpu_logical_cores);
  std::printf("Eco threads:       %" PRIu32 "\n", caps.recommended_threads);
  std::printf("Vulkan:            %s\n", caps.has_vulkan ? "yes" : "no");
  std::printf("HW video encoding: %s\n", caps.has_hw_video_enc ? "yes" : "no");
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_usage(stdout);
    return kExitOk;
  }

  const char* option = argv[1];
  if (std::strcmp(option, "-h") == 0 || std::strcmp(option, "--help") == 0) {
    print_usage(stdout);
    return kExitOk;
  }
  if (std::strcmp(option, "-v") == 0 || std::strcmp(option, "--version") == 0) {
    print_version();
    return kExitOk;
  }
  if (std::strcmp(option, "-i") == 0 || std::strcmp(option, "--info") == 0) {
    return print_info();
  }

  std::fprintf(stderr, "zaima-cli: unknown option '%s'\n\n", option);
  print_usage(stderr);
  return kExitUsage;
}

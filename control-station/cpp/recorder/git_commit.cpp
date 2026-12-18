#include "recorder/git_commit.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <memory>

#ifdef _WIN32
#define ONDOS_POPEN _popen
#define ONDOS_PCLOSE _pclose
#else
#define ONDOS_POPEN popen
#define ONDOS_PCLOSE pclose
#endif

namespace ondos::control_station {
namespace {

constexpr std::size_t kSha1HexLength = 40;
constexpr std::size_t kSha256HexLength = 64;  // a repository that uses SHA-256
constexpr std::size_t kReadChunkSize = 128;
// stderr goes into the output too, so git's complaints do not reach the console of the Recorder; parse_git_commit
// then refuses them.
constexpr char kGitCommandStart[] = "git -C \"";
constexpr char kGitCommandEnd[] = "\" rev-parse HEAD 2>&1";
constexpr char kQuote = '"';

struct PipeCloser {
  void operator()(std::FILE* pipe) const { ONDOS_PCLOSE(pipe); }
};

}  // namespace

std::optional<std::string> parse_git_commit(std::string_view git_output) {
  while (!git_output.empty() && std::isspace(static_cast<unsigned char>(git_output.back())) != 0) {
    git_output.remove_suffix(1);
  }
  const bool has_commit_length = git_output.size() == kSha1HexLength || git_output.size() == kSha256HexLength;
  const bool is_hex = std::all_of(git_output.begin(), git_output.end(),
                                  [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
  if (!has_commit_length || !is_hex) {
    return std::nullopt;
  }
  return std::string(git_output);
}

std::optional<std::string> read_git_commit(const std::filesystem::path& folder) {
  const std::string folder_text = folder.u8string();
  if (folder_text.find(kQuote) != std::string::npos) {
    return std::nullopt;  // cannot be put between the quotes of the command; a folder name with " is not ours
  }
  const std::string command = kGitCommandStart + folder_text + kGitCommandEnd;
  const std::unique_ptr<std::FILE, PipeCloser> pipe(ONDOS_POPEN(command.c_str(), "r"));
  if (!pipe) {
    return std::nullopt;
  }
  std::string output;
  std::array<char, kReadChunkSize> chunk{};
  while (std::fgets(chunk.data(), static_cast<int>(chunk.size()), pipe.get()) != nullptr) {
    output += chunk.data();
  }
  return parse_git_commit(output);
}

}  // namespace ondos::control_station

#include "pae/protocol_loader.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace {
int failures = 0;

void Check(bool ok, const char* name) {
  std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
  if (!ok) ++failures;
}

bool IsError(const pae::ProtocolLoadResult& result, std::string_view stage, std::string_view code) {
  return !result.Succeeded() && !result.protocol.HasValue() && result.failure &&
         result.failure->diagnostic.stage == stage && result.failure->diagnostic.code == code &&
         !result.failure->diagnostic.description.empty();
}
}  // namespace

int main() {
  const auto root = std::filesystem::u8path(PAE_TEST_SOURCE);
  const auto yaml = root / "examples/yaml_sdk_consumer/synthetic_fixed_message.pae.yaml";
  const auto json = root / "examples/config/synthetic_stream_framing_slice.pae.json";

  const auto loaded = pae::LoadProtocolFile(yaml);
  Check(loaded.Succeeded() && loaded.protocol.Protocol() &&
            loaded.protocol.Protocol()->id == "synthetic_yaml_sdk", "yaml_file");
  pae::ProtocolLoadOptions options;
  options.format = pae::ConfigFormat::JSON;
  const auto strict = pae::LoadProtocolFile(json, options);
  Check(strict.Succeeded() && strict.protocol.PipelineCount() > 0, "strict_json_file");
  Check(IsError(pae::LoadProtocolFile(root), "read", "NOT_REGULAR_FILE"), "reject_directory");
  Check(IsError(pae::LoadProtocolFile(yaml / "not_there"), "read", "NOT_REGULAR_FILE"),
        "reject_missing_file");
  Check(IsError(pae::LoadProtocolText("a: ["), "convert", "INVALID_YAML"),
        "reject_malformed_yaml");
  const auto broken = pae::LoadProtocolText("{", options);
  Check(IsError(broken, "compile", "JSON_SYNTAX_ERROR") &&
            broken.failure->compiler && !broken.failure->yaml_location, "strict_json_diagnostic");

  std::ifstream in(yaml, std::ios::binary);
  std::string text(std::istreambuf_iterator<char>{in}, {});
  const auto bad = pae::LoadProtocolText("unexpected_parameter: 42\n" + text);
  Check(IsError(bad, "compile", "UNKNOWN_PROPERTY") && bad.failure->compiler &&
            bad.failure->compiler->json_pointer == "/unexpected_parameter" &&
            bad.failure->yaml_location && bad.failure->yaml_location->key_line == 1 &&
            !bad.failure->yaml_location->ancestor_fallback, "yaml_exact_location");
  const std::string entry = "resource_profile: desktop";
  const auto start = text.find(entry);
  if (start == std::string::npos) return 2;
  text.erase(start, entry.size());
  const auto missing = pae::LoadProtocolText(text);
  Check(IsError(missing, "compile", "MISSING_PROPERTY") &&
            missing.failure->yaml_location && missing.failure->yaml_location->ancestor_fallback,
        "yaml_nearest_parent_not_exact");

  // 运行诊断只解释现有回执，不改变编解码结果和通道状态。
  pae::StreamSubmitResult wait;
  wait.status = pae::StreamFramerStatus::OK;
  wait.stop_reason = pae::StreamFramerStopReason::NEED_MORE;
  Check(!pae::DescribeFailure(wait), "waiting_is_not_failure");
  wait.last_issue = pae::StreamFramingIssue::RECORD_TOO_LONG;
  auto frame = pae::DescribeFailure(wait);
  Check(frame && frame->stage == "framing" && frame->code == "RECORD_TOO_LONG", "framing_issue");
  pae::HostOperationResult mixed;
  mixed.status = pae::HostStatus::CODEC_FAILED;
  mixed.codec_status = pae::CodecStatus::OK;
  auto& failure = mixed.last_codec_failure.emplace();
  failure.status = pae::CodecStatus::INTEGRITY_FAILED;
  failure.candidate_index = 1;
  failure.message_index = 0;
  const auto issue = pae::DescribeFailure(mixed, pae::HostAction::DECODE);
  Check(issue && issue->stage == "decode" && issue->code == "INTEGRITY_FAILED" &&
            issue->message_index == 0 && issue->candidate_index == 1 && !issue->field_flat_index,
        "keep_failure_after_valid_frame");
  mixed.status = pae::HostStatus::CALLBACK_FAILED;
  const auto delivery = pae::DescribeFailure(mixed, pae::HostAction::DECODE);
  Check(delivery && delivery->stage == "delivery", "callback_failure_not_codec");
  return failures == 0 ? 0 : 1;
}

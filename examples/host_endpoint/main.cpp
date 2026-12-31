#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include <optional>

#include "pae/compiler.h"
#include "pae/host_endpoint.h"

struct Captured {
  std::size_t decoded = 0U;
  std::string encoded;
};

pae::HostCallbackAction CaptureOutput(const pae::HostOutputView& output, void* data) {
  auto& value = *static_cast<Captured*>(data);
  if (output.action == pae::HostAction::DECODE) {
    ++value.decoded;
  } else {
    value.encoded.assign(reinterpret_cast<const char*>(output.bytes.data), output.bytes.size);
  }
  return pae::HostCallbackAction::STOP;
}

int main(int argc, char** argv) {
  if (argc != 2) return 1;

  // 1. 只编译一次，按配置中的 ID 找到管线和发送消息。
  std::ifstream file(argv[1], std::ios::binary);
  const std::string json{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  const auto compiled = pae::CompileProtocolJson(json);
  if (!compiled.Succeeded()) return 2;
  const auto& protocol = *compiled.Compiled();
  std::optional<std::size_t> pipeline;
  for (std::size_t i = 0U; i < protocol.PipelineCount(); ++i) {
    const auto info = protocol.Pipeline(i);
    if (info && info->id == "ascii_pipeline") {
      pipeline = info->index;
      break;
    }
  }
  if (!pipeline) return 3;
  std::optional<std::size_t> message;
  for (std::size_t i = 0U; i < protocol.MessageCount(); ++i) {
    const auto info = protocol.Message(i);
    if (info && info->id == "encode_only") {
      message = info->index;
      break;
    }
  }

  // 2. 同名端点按动作区分。预建两条接收流，本例用 Find 的默认流。
  pae::HostBindingSpec receive;
  receive.endpoint_key = "device";
  receive.action = pae::HostAction::DECODE;
  receive.pipeline_index = *pipeline;
  receive.decode_stream_count = 2U;
  pae::HostBindingSpec send;
  send.endpoint_key = receive.endpoint_key;
  send.action = pae::HostAction::ENCODE;
  send.pipeline_index = *pipeline;
  const pae::HostBindingSpec specs[] = {receive, send};
  auto created = pae::CreateHostEndpoint(protocol, specs, std::size(specs));
  if (!created.host) return 3;
  auto& host = *created.host;
  Captured captured;
  const pae::HostOutputSink sink{CaptureOutput, &captured};
  const auto rx = host.Find("device", pae::HostAction::DECODE);
  if (rx.status != pae::HostStatus::OK) return 4;
  const std::string input = "ONLY\r\nONLY\r\n";
  std::size_t offset = 0U;

  // 3. 每次回调都停。只重提交未消费的后缀，输入用完后按需驱动内部工作。
  for (std::size_t step = 0U; step < 16U; ++step) {
    const auto before = host.Observe(rx.handle);
    if (before.status != pae::HostStatus::OK || !before.stream) return 4;
    if (offset == input.size() && !before.framing.has_internal_work) break;
    const pae::ByteView suffix{reinterpret_cast<const std::uint8_t*>(input.data()) + offset,
                               input.size() - offset};
    const auto result = suffix.size == 0U ? host.Continue(rx.handle, sink)
                                          : host.Push(rx.handle, suffix, sink);
    if (result.status != pae::HostStatus::OK || !result.framing_attempted ||
        result.framing.bytes_consumed > suffix.size)
      return 4;
    offset += result.framing.bytes_consumed;
    if (!result.framing.bytes_consumed && !result.framing.candidates_delivered &&
        !result.framing.work_units_used)
      return 5;
  }

  // 4. 单独组包，核对完整输出以及接收端是否还有待处理工作。
  const auto tx = host.Find("device", pae::HostAction::ENCODE);
  if (!message || tx.status != pae::HostStatus::OK) return 6;
  const auto encoded = host.Encode(tx.handle, *message, nullptr, 0U, sink);
  const auto after = host.Observe(rx.handle);
  if (offset != input.size() || captured.decoded != 2U || encoded.status != pae::HostStatus::OK ||
      captured.encoded != "SEND\r\n" || after.status != pae::HostStatus::OK ||
      after.framing.has_internal_work)
    return 6;
  std::cout << "HOST_ENDPOINT_EXAMPLE=PASS (offline synthetic only)\n";
  return 0;
}

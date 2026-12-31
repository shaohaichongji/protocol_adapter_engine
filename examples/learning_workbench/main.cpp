#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include <pae/binding.h>
#include <pae/diagnostic.h>
#include <pae/host_endpoint.h>
#include <pae/protocol_loader.h>
#include <pae/version.h>

namespace {
namespace fs = std::filesystem;
using pae::Binding;
using Frame = std::array<std::uint8_t, 3>;

void Check(bool ok, const char* step) {
  if (!ok) throw std::runtime_error(step);
}

template <typename T>
T Checked(pae::BindingResult<T> result, std::string_view step) {
  if (!result) {
    throw std::runtime_error(std::string(step) + " BindingStatus=" +
                             std::to_string(static_cast<int>(result.status)));
  }
  return std::move(result.value);
}

pae::ByteView Bytes(std::string_view text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool Equals(pae::ByteView actual, std::string_view expected) {
  return actual.size == expected.size() && actual.data &&
         std::equal(expected.begin(), expected.end(), actual.data);
}

fs::path Assets(const char* program) {
  // 【启动 01】Windows 直接取宽字符路径，避免中文目录经过本机窄字符编码。
#ifdef _WIN32
  (void)program;
  std::wstring path(32768, L'\0');
  const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  Check(length > 0 && length < path.size(), "GetModuleFileNameW");
  path.resize(length);
  return fs::path(path).parent_path() / "assets";
#else
  return fs::canonical(program).parent_path() / "assets";
#endif
}

pae::CompiledProtocol Load(const fs::path& directory, const char* file, pae::ConfigFormat format) {
  // 【配置 01】文件名决定读哪个资产，格式由调用者明确指定。
  pae::ProtocolLoadOptions options;
  options.format = format;
  // 【编译 01】便捷入口同时完成读取、前端转换和计划编译。成功后复用冻结实例。
  auto result = pae::LoadProtocolFile(directory / file, options);
  if (!result.Succeeded()) {
    if (result.failure) {
      const auto& error = *result.failure;
      std::cerr << error.diagnostic.stage << '/' << error.diagnostic.code << ' '
                << error.diagnostic.description << ' ' << error.detail << '\n';
    }
    throw std::runtime_error(file);
  }
  return std::move(result.protocol);
}

auto MakeCodec(const pae::CompiledProtocol& plan) {
  auto created = pae::CreateCompleteRecordCodec(plan);
  Check(created.status == pae::CodecStatus::OK && created.codec, "CreateCompleteRecordCodec");
  return std::move(created.codec);
}

pae::DecodedRecordView Decode(pae::CompleteRecordCodec& codec, const pae::MessageId& message,
                              pae::ByteView input) {
  auto result = Binding::Decode(codec, message, input);
  if (result.status == pae::BindingStatus::CODEC_ERROR) {
    if (auto error = pae::DescribeFailure(result.value)) {
      std::cerr << error->stage << '/' << error->code << ' ' << error->description << '\n';
    }
  }
  auto decoded = Checked(std::move(result), "Decode");
  Check(decoded.status == pae::CodecStatus::OK && decoded.record.HasValue(), "Decode record");
  return decoded.record;
}

template <std::size_t N>
void Encode(pae::CompleteRecordCodec& codec, const pae::MessageId& message,
            const std::array<pae::BoundValue, N>& inputs, pae::MutableByteBuffer output) {
  auto result = Binding::Encode(codec, message, inputs, output);
  if (result.status == pae::BindingStatus::CODEC_ERROR) {
    std::cerr << "Encode CodecStatus=" << static_cast<int>(result.value.status) << '\n';
  }
  const auto encoded = Checked(std::move(result), "Encode");
  Check(encoded.status == pae::CodecStatus::OK && encoded.bytes_written == output.capacity,
        "Encode size");
}

void Binary(const pae::CompiledProtocol& plan) {
  // 【绑定 01】先找到通道和消息，再按名字与类型拿字段，后续直接传句柄。
  const auto pipeline = Checked(Binding::Pipeline(plan, "synthetic_rx"), "synthetic_rx");
  const auto message = Checked(Binding::Message(plan, pipeline, "synthetic_message"), "synthetic_message");
  const auto field = Checked(Binding::Field(plan, message, "synthetic_value", pae::ValueKind::UINT64),
                             "synthetic_value");
  auto codec = MakeCodec(plan);

  // 【解析 01】第一字节匹配消息，后两字节按大端读取，12 34 应得到 4660。
  const Frame input = {0xAA, 0x12, 0x34};
  const pae::ByteView frame{input.data(), input.size()};
  const auto record = Decode(*codec, message, frame);
  const auto value = Checked(Binding::Read(record, field), "Read synthetic_value");
  Check(value.UInt64() == 4660U, "AA 12 34 -> 4660");

  // 【组包 01】换一个数值独立验证发送方向。调用后不再使用上一次的借用视图。
  const std::array inputs = {pae::BoundValue(field, std::uint64_t{258})};
  Frame output{};
  const pae::MutableByteBuffer buffer{output.data(), output.size()};
  Encode(*codec, message, inputs, buffer);
  const Frame expected = {0xAA, 0x01, 0x02};
  Check(output == expected, "258 -> AA 01 02");
  std::cout << "Binary AA 12 34 -> 4660; 258 -> AA 01 02\n";
}

void Text(const pae::CompiledProtocol& plan) {
  // 【文本 01】同一消息的收发模板各有自己的字段。先按接收模板读取两个字节串。
  const auto pipeline = Checked(Binding::Pipeline(plan, "ascii_pipeline"), "ascii_pipeline");
  const auto message = Checked(Binding::Message(plan, pipeline, "greeting"), "greeting");
  const auto bind = [&](std::string_view id) {
    return Checked(Binding::Field(plan, message, id, pae::ValueKind::BYTES), id);
  };
  const auto name = bind("name");
  const auto code = bind("rx_code");
  const auto tag = bind("tx_tag");
  auto codec = MakeCodec(plan);
  const auto record = Decode(*codec, message, Bytes("RX A!OK\r\n"));
  const auto received = Checked(Binding::Read(record, name), "Read name").Bytes();
  const auto reply = Checked(Binding::Read(record, code), "Read rx_code").Bytes();
  Check(received && Equals(*received, "A") && reply && Equals(*reply, "OK"), "RX fields");

  // 【快照 01】名字借用了输入。在复用 codec 前，只复制稍后仍要使用的名字。
  const std::array selected = {name};
  const auto saved = Checked(Binding::Snapshot(record, message, selected), "Snapshot name");
  Check(saved.pipeline_id == "ascii_pipeline" && saved.message_id == "greeting" &&
        saved.fields.size() == 1 && saved.fields.front().id == "name", "Snapshot identity");
  const auto& copy = std::get<pae::FieldBytes>(saved.fields.front().value);
  const pae::ByteView saved_name{copy.data(), copy.size()};

  // 【文本 02】发送模板改用 tx_tag。输出逐字节比较，包含末尾的回车和换行。
  const std::array inputs = {pae::BoundValue(name, saved_name), pae::BoundValue(tag, Bytes("Z"))};
  constexpr std::string_view expected = "TX A!Z\r\n";
  std::array<std::uint8_t, expected.size()> output{};
  const pae::MutableByteBuffer buffer{output.data(), output.size()};
  Encode(*codec, message, inputs, buffer);
  const pae::ByteView sent{output.data(), output.size()};
  Check(Equals(sent, expected) && Equals(saved_name, "A"), "TX bytes or saved name");
  std::cout << "ASCII name=A rx_code=OK snapshot=A TX A!Z\\r\\n\n";
}

struct Delivery {
  pae::FieldId field;
  std::array<std::uint64_t, 3> values{};
  std::size_t count = 0;
  bool valid = true;
};

pae::HostCallbackAction Receive(const pae::HostOutputView& output, void* context) noexcept {
  // 【流式 02】回调结束前取出数值。留下自有整数，避免保存临时视图。
  auto& delivery = *static_cast<Delivery*>(context);
  const auto field = Binding::Read(output.record, delivery.field);
  if (output.action != pae::HostAction::DECODE || !field || delivery.count >= delivery.values.size()) {
    delivery.valid = false;
    return pae::HostCallbackAction::STOP;
  }
  const auto number = field.value.UInt64();
  if (!number) {
    delivery.valid = false;
    return pae::HostCallbackAction::STOP;
  }
  delivery.values[delivery.count++] = *number;
  return pae::HostCallbackAction::CONTINUE;
}

void Stream(const pae::CompiledProtocol& plan) {
  // 【流式 01】先按名称绑定，再取得本次编译分配的下标。配置重排后无需改代码。
  const auto channel = Checked(Binding::Pipeline(plan, "synthetic_rx"), "stream channel");
  const auto pipeline = Checked(Binding::Describe(plan, channel), "stream pipeline");
  pae::HostBindingSpec spec;
  spec.endpoint_key = "bench";
  spec.action = pae::HostAction::DECODE;
  spec.pipeline_index = pipeline.index;
  auto created = pae::CreateHostEndpoint(plan, &spec, 1);
  Check(created.status == pae::HostStatus::OK && created.host, "CreateHostEndpoint");
  auto& host = *created.host;
  auto find = [&]() {
    const auto found = host.Find(spec.endpoint_key, spec.action);
    Check(found.status == pae::HostStatus::OK, "Find bench");
    return found.handle;
  };
  auto handle = find();
  const auto message = Checked(Binding::Message(plan, channel, "synthetic_message"), "stream message");
  Delivery delivery;
  delivery.field = Checked(Binding::Field(plan, message, "synthetic_value", pae::ValueKind::UINT64),
                           "stream value");
  const pae::HostOutputSink sink{Receive, &delivery};

  auto push = [&](const auto& chunk, std::size_t expected) {
    const pae::ByteView bytes{chunk.data(), chunk.size()};
    const auto result = host.Push(handle, bytes, sink);
    if (auto error = pae::DescribeFailure(result, spec.action)) {
      std::cerr << error->stage << '/' << error->code << ' ' << error->description << '\n';
      throw std::runtime_error("Push");
    }
    // 【校验 01】分别对照消费量、解码成功数和业务回调数，半包允许零次解码。
    Check(result.status == pae::HostStatus::OK && !result.reset_required &&
          result.bytes_consumed == chunk.size() && result.candidates == expected &&
          result.decode_attempts == expected && result.decode_successes == expected &&
          result.decode_failures == 0 && result.business_callbacks_returned == expected &&
          delivery.valid, "Push accounting");
    return result;
  };
  // 【校验 02】三字节已足够切成一帧，但首字节不是配置要求的 AA。
  // 报文边界明确，所以这三个字节被消费，业务回调不能得到任何数据。
  const Frame wrong = {0xAB, 0x00, 0x08};
  const pae::ByteView wrong_bytes{wrong.data(), wrong.size()};
  const auto rejected = host.Push(handle, wrong_bytes, sink);
  const auto issue = pae::DescribeFailure(rejected, spec.action);
  Check(rejected.status == pae::HostStatus::CODEC_FAILED &&
        rejected.bytes_consumed == wrong.size() && rejected.candidates == 1 &&
        rejected.decode_failures == 1 && rejected.decode_successes == 0 &&
        rejected.business_callbacks_returned == 0 && !rejected.reset_required &&
        delivery.count == 0 && issue && issue->stage == "decode" &&
        issue->code == "UNKNOWN_MESSAGE" && issue->candidate_index == 0,
        "wrong marker must be consumed but not delivered");
  std::cout << "Rejected " << issue->stage << '/' << issue->code << "; delivered=0\n";

  // 不重发、不复位；下面在同一通道接着送正确输入，预期依次收到 7 和 9。
  const std::array<std::uint8_t, 2> head = {0xAA, 0x00};
  const auto first = push(head, 0);
  // 【状态 01】只收到两字节时观察缓存。下一批先补齐第一帧，再紧跟完整第二帧。
  const auto partial = host.Observe(handle);
  Check(partial.status == pae::HostStatus::OK && partial.stream && partial.buffered_bytes == 2U &&
        partial.generation == first.generation && delivery.count == 0, "partial frame");
  const std::array<std::uint8_t, 4> tail = {0x07, 0xAA, 0x00, 0x09};
  const auto joined = push(tail, 2);
  const auto drained = host.Observe(handle);
  Check(drained.status == pae::HostStatus::OK && drained.buffered_bytes == 0U &&
        drained.last_operation && drained.last_operation->decode_successes == 2 &&
        joined.generation == partial.generation && delivery.count == 2 &&
        delivery.values.front() == 7 && delivery.values.at(1) == 9, "joined frames");
  std::cout << "Stream buffered=2 then 0; values=7,9\n";

  // 【状态 02】模拟重新连接。丢弃残留半包，重新查找句柄，再从完整边界接收。
  const auto pending = push(head, 0);
  Check(host.Reset(handle) == pae::HostStatus::OK, "Reset");
  handle = find();
  const auto clean = host.Observe(handle);
  Check(clean.status == pae::HostStatus::OK && clean.generation != pending.generation &&
        clean.buffered_bytes == 0U && !clean.last_operation && !clean.reset_required, "Reset state");
  const Frame fresh = {0xAA, 0x01, 0x02};
  const auto resumed = push(fresh, 1);
  const std::array<std::uint64_t, 3> expected = {7, 9, 258};
  Check(resumed.generation == clean.generation && delivery.count == expected.size() &&
        delivery.values == expected, "recovered values");
  std::cout << "Reset buffered=0; resumed=258\n";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 1 && argv && argv[0], "usage: pae_learning_workbench");
    const auto assets = Assets(argv[0]);
    Check(pae::kPublicApiVersion == pae::LibraryVersion(), "SDK version mismatch");
    std::cout << "PAE SDK " << pae::LibraryVersion() << '\n';
    const auto binary = Load(assets, "binary.pae.yaml", pae::ConfigFormat::YAML);
    const auto text = Load(assets, "text.pae.json", pae::ConfigFormat::JSON);
    std::cout << "Loaded YAML + JSON\n";
    Binary(binary);
    Text(text);
    Stream(binary);
    // 【退出 01】所有对照都通过才输出成功标记，局部对象按作用域自动释放。
    std::cout << "PAE_LEARNING_WORKBENCH_PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "PAE learning workbench failed: " << error.what() << '\n';
  } catch (...) {
    std::cerr << "PAE learning workbench failed: unknown exception\n";
  }
  return 1;
}

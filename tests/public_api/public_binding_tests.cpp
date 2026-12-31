#include "pae/binding.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

using namespace pae;
using B = Binding;
using S = BindingStatus;

void Check(bool condition, const char* label) {
  if (!condition) throw std::runtime_error(label);
}

template <typename T>
T Require(BindingResult<T> result) {
  if (!result) throw std::runtime_error("binding status " + std::to_string(static_cast<int>(result.status)));
  return std::move(result.value);
}

std::string Load(const char* path) {
  std::ifstream input(path, std::ios::binary);
  Check(input.is_open(), "open config");
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

CompiledProtocol Compile(const std::string& json) {
  auto result = CompileProtocolJson(json);
  Check(result.Compiled() != nullptr, "compile config");
  return std::move(result).TakeCompiled();
}

std::unique_ptr<CompleteRecordCodec> Create(const CompiledProtocol& compiled) {
  auto result = CreateCompleteRecordCodec(compiled);
  Check(result.codec != nullptr, "create codec");
  return std::move(result.codec);
}

DecodedSnapshot Exchange(const std::string& json) {
  auto compiled = Compile(json);
  auto codec = Create(compiled);
  const auto pipeline = Require(B::Pipeline(compiled, "host_to_fixture"));
  Check(Require(B::Describe(compiled, pipeline)).id == "host_to_fixture", "bound pipeline");
  const auto message = Require(B::Message(compiled, pipeline, "lab_command"));
  const auto length = Require(B::Field(compiled, message, "record_length"));
  const auto transaction = Require(B::Field(compiled, message, "transaction_id"));
  const auto payload = Require(B::Field(compiled, message, "payload_tag", ValueKind::BYTES));
  const auto mode = Require(B::Field(compiled, message, "operating_mode"));
  const auto active = Require(B::Enum(compiled, mode, "mode_active"));
  Check(B::Pipeline(compiled, "missing").status == S::NOT_FOUND, "unknown pipeline");
  Check(B::Message(compiled, pipeline, "lab_report").status == S::WRONG_DIRECTION, "direction");
  Check(B::Field(compiled, message, "missing").status == S::NOT_FOUND, "unknown field");
  Check(B::Field(compiled, message, "payload_tag", ValueKind::BOOL).status == S::TYPE_MISMATCH, "kind");
  Check(B::Enum(compiled, length, "mode_active").status == S::TYPE_MISMATCH, "enum owner");
  Check(B::Enum(compiled, mode, "missing").status == S::NOT_FOUND, "unknown entry");

  // 1. 独立给出小端线序和常量，按不同顺序传入字段。
  const std::array<std::uint8_t, 13> expected{13, 0, 0xA7, 0x31, 3, 2, 1, 0, 255, 5, 6, 2, 0};
  const ByteView bytes{expected.data() + 7, 4};
  const std::array inputs{BoundValue(active), BoundValue(payload, bytes),
                          BoundValue(transaction, std::uint64_t{0x010203}),
                          BoundValue(length, std::uint64_t{13})};
  std::array<std::uint8_t, 13> output{};
  const MutableByteBuffer buffer{output.data(), output.size()};
  const auto encoded = Require(B::Encode(*codec, message, inputs, buffer));
  Check(encoded.bytes_written == expected.size() && output == expected, "wire bytes");
  const std::array bad{BoundValue(payload, true)};
  Check(B::Encode(*codec, message, bad, buffer).status == S::TYPE_MISMATCH, "bad encode type");

  // 2. 完全相同的配置重新编译，索引相同也必须拒绝。
  auto other = Compile(json);
  Check(B::Describe(other, pipeline).status == S::WRONG_INSTANCE, "foreign pipeline");
  auto other_codec = Create(other);
  const auto other_pipeline = Require(B::Pipeline(other, "host_to_fixture"));
  const auto other_message = Require(B::Message(other, other_pipeline, "lab_command"));
  const ByteView frame{output.data(), output.size()};
  Check(B::Decode(*other_codec, message, frame).status == S::WRONG_INSTANCE, "foreign decode");
  Check(B::Encode(*other_codec, other_message, inputs, buffer).status == S::WRONG_INSTANCE, "foreign input");
  Check(B::Field(other, message, "record_length").status == S::WRONG_INSTANCE, "foreign lookup");
  Check(B::Decode(*codec, MessageId{}, frame).status == S::INVALID_HANDLE, "invalid message");
  const auto record = Require(B::Decode(*codec, message, frame)).record;
  Check(Require(B::Read(record, transaction)).UInt64() == 0x010203U, "transaction");
  const auto foreign = Require(B::Field(other, other_message, "transaction_id"));
  Check(B::Read(record, foreign).status == S::WRONG_INSTANCE, "foreign read");
  const std::array selection{payload, mode, transaction};
  auto snapshot = Require(B::Snapshot(record, message, selection));
  Check(Require(B::Decode(*codec, message, frame)).record.HasValue(), "second frame");
  Check(B::Read(record, payload).status == S::STALE_VIEW, "expired read");
  Check(B::Snapshot(record, message, selection).status == S::STALE_VIEW, "expired snapshot");
  output.fill(0);
  return snapshot;
}

void CheckExchange(const DecodedSnapshot& snapshot) {
  Check(snapshot.pipeline_id == "host_to_fixture" && snapshot.message_id == "lab_command", "ids");
  Check(snapshot.fields.size() == 3 && snapshot.fields[0].id == "payload_tag", "selected fields");
  const FieldBytes expected{0, 255, 5, 6};
  Check(std::get<FieldBytes>(snapshot.fields[0].value) == expected, "owned bytes");
  const auto& mode = std::get<SnapshotEnum>(snapshot.fields[1].value);
  Check(mode.raw == 2 && mode.id == "mode_active", "owned enum");
  Check(std::get<std::uint64_t>(snapshot.fields[2].value) == 0x010203U, "owned unsigned");
}

void CheckNumbers(const std::string& integers, const std::string& decimals) {
  // 3. 独立构造带 sum8 的输入，覆盖有符号边界、布尔和精确十进制。
  auto compiled = Compile(integers);
  auto codec = Create(compiled);
  const auto pipeline = Require(B::Pipeline(compiled, "sample_pipeline"));
  const auto message = Require(B::Message(compiled, pipeline, "sample"));
  const auto minimum = Require(B::Field(compiled, message, "signed_min"));
  const auto enabled = Require(B::Field(compiled, message, "enabled"));
  std::array<std::uint8_t, 25> frame{};
  std::fill_n(frame.begin() + 6, 4, std::uint8_t{255});
  frame[10] = 254;
  frame[11] = 128;
  frame[20] = 161;
  frame[23] = 2;
  for (std::size_t i = 0; i < 24; ++i) frame[24] += frame[i];
  const ByteView input{frame.data(), frame.size()};
  const auto record = Require(B::Decode(*codec, message, input)).record;
  const std::array selection{minimum, enabled};
  const auto snapshot = Require(B::Snapshot(record, message, selection));
  Check(std::get<std::int64_t>(snapshot.fields.at(0).value) == INT64_MIN, "signed minimum");
  Check(std::get<bool>(snapshot.fields.at(1).value), "boolean");

  auto decimal = Compile(decimals);
  auto decimal_codec = Create(decimal);
  const auto decimal_pipeline = Require(B::Pipeline(decimal, "decimal_pipeline"));
  const auto decimal_message = Require(B::Message(decimal, decimal_pipeline, "decimal_record"));
  const auto reduced = Require(B::Field(decimal, decimal_message, "unsigned_reduced", ValueKind::DECIMAL64));
  std::array<std::uint8_t, 24> data{};
  data[7] = 1;
  data[8] = 3;
  data[23] = 4;
  const ByteView decimal_input{data.data(), data.size()};
  const auto decoded = Require(B::Decode(*decimal_codec, decimal_message, decimal_input));
  const std::array selected{reduced};
  const auto saved = Require(B::Snapshot(decoded.record, decimal_message, selected));
  const auto value = std::get<Decimal64>(saved.fields.at(0).value);
  Check(value.coefficient == 15 && value.scale == 1, "exact decimal");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 4, "expected lab exchange, int64 and decimal config paths");
    auto json = Load(argv[1]);
    CheckExchange(Exchange(json));
    // 4. 交换两段 Pipeline 的声明顺序，验证业务端仍按同一组 ID 工作。
    const auto start = json.find('{', json.find("\"pipelines\""));
    const auto split = json.find("},", start);
    const auto second = json.find('{', split);
    const auto end = json.find('}', second);
    Check(end != std::string::npos, "pipeline layout");
    const auto first_item = json.substr(start, split - start + 1);
    const auto second_item = json.substr(second, end - second + 1);
    json.replace(second, second_item.size(), first_item);
    json.replace(start, first_item.size(), second_item);
    CheckExchange(Exchange(json));
    // 字段声明顺序改变，但线上的字节位置不变。再用同一组名称和独立预期字节验证。
    const auto fields = json.find("\"fields\"");
    const auto object_start = [&](std::string_view id) {
      const auto key = json.find(id, fields);
      Check(key != std::string::npos, "field id anchor");
      return json.rfind('{', key);
    };
    const auto transaction = object_start("\"transaction_id\"");
    const auto payload = object_start("\"payload_tag\"");
    const auto mode = object_start("\"operating_mode\"");
    Check(transaction < payload && payload < mode && mode != std::string::npos, "field order");
    const auto moved = json.substr(payload, mode - payload) + json.substr(transaction, payload - transaction);
    json.replace(transaction, mode - transaction, moved);
    CheckExchange(Exchange(json));
    CheckNumbers(Load(argv[2]), Load(argv[3]));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

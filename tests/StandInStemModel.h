#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace soundsplice::testing
{
/**
    Stand-ins for an HTDemucs ONNX model, written out byte by byte, so the
    tests run the whole of stem separation - ONNX Runtime included - with no
    166 MB download. ONNX is a protocol buffer; this writes the few messages
    a model needs (onnx.proto's field numbers), nothing more.
*/
namespace onnxmodel
{
    struct Message
    {
        std::string bytes;

        void varint(std::uint64_t v)
        {
            while (v >= 0x80)
            {
                bytes += (char) ((v & 0x7f) | 0x80);
                v >>= 7;
            }
            bytes += (char) v;
        }
        void integer(int field, std::int64_t v) { varint((std::uint64_t) field << 3); varint((std::uint64_t) v); }
        void text(int field, const std::string& s)
        {
            varint(((std::uint64_t) field << 3) | 2);
            varint(s.size());
            bytes += s;
        }
        void message(int field, const Message& m) { text(field, m.bytes); }
    };

    enum : int { kFloat = 1, kInt64 = 7 };

    /** A ValueInfoProto: a float tensor called @p name, of @p shape. */
    inline Message value(const std::string& name, const std::vector<std::int64_t>& shape)
    {
        Message dims;
        for (const auto d : shape)
        {
            Message dim;
            dim.integer(1, d); // dim_value
            dims.message(1, dim);
        }
        Message tensor;
        tensor.integer(1, kFloat); // elem_type
        tensor.message(2, dims);   // shape
        Message type;
        type.message(1, tensor); // tensor_type
        Message info;
        info.text(1, name);
        info.message(2, type);
        return info;
    }

    /** A TensorProto initializer of @p type from the raw little-endian @p data. */
    template <typename T>
    Message initializer(const std::string& name, int type, const std::vector<std::int64_t>& shape, const std::vector<T>& data)
    {
        Message tensor;
        for (const auto d : shape)
            tensor.integer(1, d); // dims
        tensor.integer(2, type);  // data_type
        tensor.text(8, name);
        std::string raw(data.size() * sizeof(T), '\0');
        std::memcpy(raw.data(), data.data(), raw.size());
        tensor.text(9, raw); // raw_data
        return tensor;
    }

    inline Message node(const std::string& op, const std::vector<std::string>& inputs, const std::string& output)
    {
        Message n;
        for (const auto& input : inputs)
            n.text(1, input);
        n.text(2, output);
        n.text(4, op); // op_type
        return n;
    }

    /** A ModelProto: opset 17, as the HTDemucs exports are. */
    inline std::string model(const Message& graph, const std::string& sources)
    {
        Message opset;
        opset.text(1, "");
        opset.integer(2, 17);
        Message m;
        m.integer(1, 8); // ir_version
        m.text(2, "SoundSplice tests");
        m.message(7, graph);
        m.message(8, opset);
        if (! sources.empty())
        {
            Message entry;
            entry.text(1, "sources");
            entry.text(2, sources);
            m.message(14, entry); // metadata_props
        }
        return m.bytes;
    }
}

/** HTDemucs's interface - "mix" [1, 2, segment] in, "stems" [1, stems, 2,
    segment] out - with a network that gives stem s @p shares[s] of the mix:
    stems = Unsqueeze(mix, 1) * shares. Its metadata names the stems
    @p sources, as a model may. */
inline std::string standInStemModel(int segment, const std::vector<float>& shares, const std::string& sources = {})
{
    using namespace onnxmodel;
    const auto stems = (std::int64_t) shares.size();
    Message graph;
    graph.message(1, node("Unsqueeze", { "mix", "axes" }, "unsqueezed"));
    graph.message(1, node("Mul", { "unsqueezed", "shares" }, "stems"));
    graph.text(2, "stand-in");
    graph.message(5, initializer<std::int64_t>("axes", kInt64, { 1 }, { 1 }));
    graph.message(5, initializer<float>("shares", kFloat, { 1, stems, 1, 1 }, shares));
    graph.message(11, value("mix", { 1, 2, segment }));
    graph.message(12, value("stems", { 1, stems, 2, segment }));
    return model(graph, sources);
}

/** A model that takes a mix and gives it back, unseparated: the wrong shape. */
inline std::string passThroughModel(int segment)
{
    using namespace onnxmodel;
    Message graph;
    graph.message(1, node("Identity", { "mix" }, "out"));
    graph.text(2, "pass-through");
    graph.message(11, value("mix", { 1, 2, segment }));
    graph.message(12, value("out", { 1, 2, segment }));
    return model(graph, {});
}

} // namespace soundsplice::testing

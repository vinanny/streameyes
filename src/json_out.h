#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// 手写紧凑 JSON。每一层自己记住下一个值前面要不要加逗号。
class JsonOut {
public:
    void begin_object() { begin('{'); }
    void end_object() { end('}'); }
    void begin_array() { begin('['); }
    void end_array() { end(']'); }

    void key(const char* name) {
        comma();
        out_ += '"';
        out_ += name;
        out_ += "\":";
        pending_value_ = true;
    }

    void str(const std::string& value) {
        prepare_value();
        out_ += '"';
        for (unsigned char ch : value) {
            switch (ch) {
                case '"': out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\n': out_ += "\\n"; break;
                case '\r': out_ += "\\r"; break;
                case '\t': out_ += "\\t"; break;
                default:
                    if (ch < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                        out_ += buf;
                    } else {
                        out_ += static_cast<char>(ch);
                    }
                    break;
            }
        }
        out_ += '"';
    }

    void num(int64_t value) { raw(std::to_string(value)); }
    void boolean(bool value) { raw(value ? "true" : "false"); }
    void null() { raw("null"); }

    void real(double value) {
        if (value == static_cast<double>(static_cast<int64_t>(value))) {
            num(static_cast<int64_t>(value));
            return;
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6f", value);
        std::string text(buf);
        while (!text.empty() && text.back() == '0') {
            text.pop_back();
        }
        if (!text.empty() && text.back() == '.') {
            text.pop_back();
        }
        raw(text);
    }

    const std::string& text() const { return out_; }

private:
    void begin(char bracket) {
        prepare_value();
        out_ += bracket;
        first_.push_back(true);
    }

    void end(char bracket) {
        out_ += bracket;
        if (!first_.empty()) {
            first_.pop_back();
        }
    }

    void comma() {
        if (first_.empty()) {
            return;
        }
        if (!first_.back()) {
            out_ += ',';
        }
        first_.back() = false;
    }

    void prepare_value() {
        if (pending_value_) {
            pending_value_ = false;
            return;
        }
        comma();
    }

    void raw(const std::string& value) {
        prepare_value();
        out_ += value;
    }

    std::string out_;
    std::vector<char> first_;
    bool pending_value_ = false;
};

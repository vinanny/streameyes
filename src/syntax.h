#pragma once

#include "json_out.h"
#include "pps.h"
#include "slice.h"
#include "sps.h"

#include <string>
#include <utility>
#include <vector>

struct SyntaxNode {
    std::string name;
    size_t offset = 0;
    size_t bytes = 0;
    int frame = -1;
    std::vector<std::pair<std::string, std::string>> fields;
};

std::string nal_title(int type);
std::string slice_title(const SliceHeader& header);
std::vector<std::pair<std::string, std::string>> sps_fields(const Sps& sps);
std::vector<std::pair<std::string, std::string>> pps_fields(const Pps& pps);
std::vector<std::pair<std::string, std::string>> slice_fields(const SliceHeader& header, int poc);

// base 加在偏移上，字节范围重新分析时仍指向原文件。
void write_nodes(JsonOut& json, const std::vector<SyntaxNode>& nodes, size_t base);

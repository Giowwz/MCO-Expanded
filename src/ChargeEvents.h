#pragma once
#include <string_view>

// Three-level charge annotations: MCO_ChargeStage*, or BFCO's BFCO_ChargeStage*.
// 0 = charging starts, 1-3 = level reached, -1 = not a charge annotation.
constexpr int ChargeStage(std::string_view tag)
{
    if (tag.starts_with("BFCO_")) tag.remove_prefix(5);
    else if (tag.starts_with("MCO_")) tag.remove_prefix(4);
    else return -1;
    if (tag == "ChargeStageStart") return 0;
    if (tag == "ChargeStage1") return 1;
    if (tag == "ChargeStage2") return 2;
    return tag == "ChargeStage3" ? 3 : -1;
}

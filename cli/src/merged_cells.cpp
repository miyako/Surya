// Port of surya/inference/merged_cells.py: data-kind parent/ghost cells to
// colspan/rowspan.
#include <algorithm>

#include "surya/dom.hpp"
#include "surya/parser.hpp"

namespace surya {
namespace {
bool kind(const dom::Node* cell, const char* expected) {
    const auto* value = cell->attr("data-kind");
    return value && *value == expected;
}
}  // namespace

std::string convert_merged_cells(const std::string& html) {
    auto root = dom::parse(html);
    dom::walk(*root, [](dom::Node& table) {
        if (!table.is("table")) return;
        std::vector<dom::Node*> rows;
        dom::walk(table, [&](dom::Node& node) { if (node.is("tr")) rows.push_back(&node); });
        std::vector<std::vector<dom::Node*>> grid(rows.size());
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (auto& child : rows[r]->children)
                if (child->is("td") || child->is("th")) grid[r].push_back(child.get());
        const auto ghost = [&](std::size_t r, std::size_t c) {
            return r < grid.size() && c < grid[r].size() && kind(grid[r][c], "ghost");
        };
        for (std::size_t r = 0; r < grid.size(); ++r) {
            for (std::size_t c = 0; c < grid[r].size(); ++c) {
                auto* cell = grid[r][c];
                if (!kind(cell, "parent")) continue;
                std::size_t colspan = 1, rowspan = 1;
                while (ghost(r, c + colspan)) ++colspan;
                for (;; ++rowspan) {
                    bool all = r + rowspan < grid.size();
                    for (std::size_t d = 0; all && d < colspan; ++d) all = ghost(r + rowspan, c + d);
                    if (!all) break;
                }
                if (colspan > 1) cell->set_attr("colspan", std::to_string(colspan));
                if (rowspan > 1) cell->set_attr("rowspan", std::to_string(rowspan));
                for (const char* name : {"data-cs", "data-rs", "data-kind"}) cell->remove_attr(name);
            }
        }
        for (auto* row : rows) {
            auto& cells = row->children;
            cells.erase(std::remove_if(cells.begin(), cells.end(), [](const auto& child) {
                return (child->is("td") || child->is("th")) && kind(child.get(), "ghost");
            }), cells.end());
        }
    });
    return dom::serialize_children(*root);
}

}  // namespace surya

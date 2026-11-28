#include "view_protocol_internal.hpp"

namespace nw::server {
using namespace view_wire;

namespace view_wire {
bool object_columns(std::span<const smalls::RecordColumn> columns)
{
    return std::ranges::any_of(columns, [](const auto& column) { return column.type == smalls::DataValueType::object; });
}

void write_record_columns(Writer& w, const std::vector<smalls::RecordColumn>& columns,
    smalls::DataValueType maximum)
{
    require_with_context(!columns.empty() && columns.size() <= smalls::record_snapshot_fields_limit, "Record schema requires 1..64 columns");
    w.rows(columns);
    for (size_t c = 0; c < columns.size(); ++c) {
        const auto& column = columns[c];
        ERRARE("[server/record-wire] column {} '{}' tag {} fixed {} extent {}", c, std::string_view{column.name},
            uint32_t(column.type), column.fixed_array, column.extent);
        require_with_context(!column.name.empty() && !column.declared_type.empty() && !column.element_type.empty(), "Empty record column identifier");
        require_with_context(column.type >= smalls::DataValueType::integer && column.type <= maximum
                && column.offset == 0 && column.extent > 0 && column.extent <= smalls::record_snapshot_page_limit
                && (column.fixed_array || column.extent == 1),
            "Invalid record column tag, shape or offset");
        for (size_t previous = 0; previous < c; ++previous) {
            require_with_context(columns[previous].name != column.name, "Repeated record column name");
        }
        w.string(column.name, 256);
        w.string(column.declared_type, 256);
        w.string(column.element_type, 256);
        w.u8(uint8_t(column.type));
        w.boolean(column.fixed_array);
        w.u32(column.extent);
    }
}

void read_record_columns(Reader& r, std::vector<smalls::RecordColumn>& columns,
    smalls::DataValueType maximum)
{
    r.rows(columns, smalls::record_snapshot_fields_limit, 18, [&](auto& column) {
        r.string(column.name, 256);
        r.string(column.declared_type, 256);
        r.string(column.element_type, 256);
        column.type = static_cast<smalls::DataValueType>(r.u8());
        require_with_context(column.type <= maximum, "Record column tag is unsupported by this protocol version");
        column.fixed_array = r.boolean();
        column.extent = r.u32();
    });
}

void write(Writer& w, const InformationRecordSchema& record)
{
    ERRARE("[server/information-wire] record '{}' clients {} columns {} parameters {}", std::string_view{record.schema},
        uint32_t(record.clients), record.columns.size(), record.parameters.size());
    require_with_context(record.clients <= 3, "Invalid record audience mask");
    w.u8(record.clients);
    if (!record.clients) { return; } // Empty disabled metadata is checked for every manifest version.
    require_with_context(!record.schema.empty(), "Empty information record schema");
    require_with_context(record.parameters.size() <= smalls::profile_record_parameters_limit, "Information records support 0..3 integer parameters");
    w.string(record.schema, 256);
    write_record_columns(w, record.columns, smalls::DataValueType::object);
    w.rows(record.parameters);
    for (size_t i = 0; i < record.parameters.size(); ++i) {
        const auto& parameter = record.parameters[i];
        ERRARE("[server/information-wire] parameter {} '{}'", i, std::string_view{parameter});
        require_with_context(!parameter.empty() && std::find(record.parameters.begin(), record.parameters.begin() + i, parameter) == record.parameters.begin() + i,
            "Record parameters require distinct nonempty names");
        w.string(parameter, 256);
    }
}

void write(Writer& w, const RuleCatalogueManifestView& value)
{
    ERRARE("[server/rule-wire] manifest generation {} catalogues {}", value.generation, value.catalogues.size());
    require_with_context(value.generation && value.catalogues.size() <= rule_catalogues_limit, "Invalid rule catalogue generation/count");
    header(w, 12, 0, value.context);
    w.u64(value.generation);
    w.rows(value.catalogues);
    for (size_t i = 0; i < value.catalogues.size(); ++i) {
        const auto& row = value.catalogues[i];
        ERRARE("[server/rule-wire] catalogue {} '{}' language {} total {} columns {}", i + 1,
            std::string_view{row.name}, uint32_t(row.language), row.total, row.columns.size());
        require_with_context(!row.name.empty() && !row.schema.empty(), "Rule catalogue identifiers are empty");
        require_with_context(row.clients == smalls::PropsetClient::game || row.clients == smalls::PropsetClient::toolset
                || row.clients == smalls::PropsetClient::shared,
            "Invalid rule catalogue audience");
        require_with_context(row.language == LanguageID::invalid || !Language::to_string(row.language).empty(), "Unknown rule catalogue language");
        require_with_context(row.total <= smalls::record_snapshot_rows_limit && !row.columns.empty()
                && row.columns.size() <= smalls::record_snapshot_fields_limit,
            "Invalid rule catalogue row/column count");
        if (i) {
            const auto& prior = value.catalogues[i - 1];
            require_with_context(std::tie(prior.name, prior.language) < std::tie(row.name, row.language),
                "Rule catalogue names/languages must be unique and sorted");
        }
        w.string(row.name, 256);
        w.string(row.schema, 256);
        w.u8(uint8_t(row.clients));
        w.u32(uint32_t(row.language));
        w.u32(row.total);
        require_with_context(row.columns.front().type == smalls::DataValueType::integer && !row.columns.front().fixed_array,
            "Rule catalogue key must be a scalar integer");
        write_record_columns(w, row.columns);
    }
}

void read(Reader& r, RuleCatalogueManifestView& value)
{
    (void)header(r, 12, value.context);
    value.generation = r.u64();
    r.rows(value.catalogues, rule_catalogues_limit, 21, [&](auto& row) {
        r.string(row.name, 256);
        r.string(row.schema, 256);
        row.clients = static_cast<smalls::PropsetClient>(r.u8());
        row.language = static_cast<LanguageID>(r.u32());
        row.total = r.u32();
        read_record_columns(r, row.columns);
    });
    Writer check{{}, {0, rule_catalogue_view_bytes_limit}, {0, rule_catalogue_view_bytes_limit}, true};
    check.owned.add(sizeof(value));
    write(check, value);
}

void write(Writer& w, const RuleCataloguePagesView& value)
{
    ERRARE("[server/rule-wire] pages generation {} manifest {} count {}", value.generation, value.manifest_subscription, value.pages.size());
    require_with_context(value.generation && value.manifest_subscription
            && value.manifest_subscription < value.context.subscription
            && !value.pages.empty() && value.pages.size() <= smalls::record_snapshot_batch_limit,
        "Invalid rule page generation, manifest subscription or page count");
    header(w, 13, 0, value.context);
    w.u64(value.generation);
    w.u64(value.manifest_subscription);
    w.rows(value.pages);
    for (size_t i = 0; i < value.pages.size(); ++i) {
        const auto& page = value.pages[i];
        ERRARE("[server/rule-wire] catalogue {} page {} ints {} floats {} bools {} strings {}", page.catalogue, page.page,
            page.integers.size(), page.reals.size(), page.booleans.size(), page.strings.size());
        require_with_context(page.catalogue && page.catalogue <= rule_catalogues_limit
                && page.page < smalls::record_snapshot_rows_limit / smalls::record_snapshot_page_limit,
            "Rule catalogue/page ID is outside protocol bounds");
        for (size_t previous = 0; previous < i; ++previous) {
            require_with_context(page.catalogue != value.pages[previous].catalogue || page.page != value.pages[previous].page,
                "Repeated rule catalogue page");
        }
        w.u32(page.catalogue);
        w.u32(page.page);
        write_record_values(w, page);
    }
}

void read(Reader& r, RuleCataloguePagesView& value)
{
    (void)header(r, 13, value.context);
    value.generation = r.u64();
    value.manifest_subscription = r.u64();
    r.rows(value.pages, smalls::record_snapshot_batch_limit, 24, [&](auto& page) {
        page.catalogue = r.u32();
        page.page = r.u32();
        read_record_values(r, page);
    });
    Writer check{{}, {0, rule_catalogue_view_bytes_limit}, {0, rule_catalogue_view_bytes_limit}, true};
    check.owned.add(sizeof(value));
    write(check, value);
}

void write(Writer& w, const InformationRecordsView& value)
{
    ERRARE("[server/record-wire] scope {} schema {} rules {} manifest {} results {}", value.scope.to_ull(),
        value.generation, value.catalogue_generation, value.manifest_subscription, value.results.size());
    require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::area || value.scope.type == ObjectType::module || standalone_view_scope(value.scope)), "Invalid information record scope");
    require_with_context(value.generation && value.catalogue_generation && value.manifest_subscription
            && value.manifest_subscription < value.context.subscription,
        "Invalid record generations or manifest subscription");
    require_with_context(!value.results.empty() && value.results.size() <= smalls::record_snapshot_batch_limit, "Record response requires 1..16 results");
    header(w, 14, 0, value.context);
    w.u64(value.scope.to_ull());
    w.u64(value.generation);
    w.u64(value.manifest_subscription);
    w.u64(value.catalogue_generation);
    w.rows(value.results);
    for (size_t i = 0; i < value.results.size(); ++i) {
        const auto& result = value.results[i];
        ERRARE("[server/record-wire] result {} owner {} view {} rows {} pages {}", i, result.selection.owner.to_ull(), result.selection.view, result.total, result.pages.size());
        require_with_context(value.scope.type == ObjectType::module ? result.selection.owner == value.scope : result.selection.owner.type != ObjectType::module,
            "Record response owner does not match scope kind");
        require_with_context(result.total <= smalls::record_snapshot_rows_limit
                && result.pages.size() == std::max(1u, (result.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit),
            "Record response must contain every page exactly once");
        for (size_t prior = 0; prior < i; ++prior) {
            require_with_context(value.results[prior].selection != result.selection, "Repeated record result");
        }
        selection(w, result.selection);
        w.u32(result.total);
        w.rows(result.pages);
        for (const auto& page : result.pages) {
            write_record_values(w, page);
            require_with_context(page.objects.size() <= rule_page_cells_limit, "Record object buffer exceeds its bound");
            w.rows(page.objects);
            for (size_t c = 0; c < page.objects.size(); ++c) {
                ERRARE("[server/record-wire] object cell {} handle={}", c, page.objects[c].to_ull());
                require_with_context(smalls::valid_record_object(page.objects[c]), "Malformed record object reference");
                w.u64(page.objects[c].to_ull());
            }
        }
    }
}

void read(Reader& r, InformationRecordsView& value)
{
    (void)header(r, 14, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    value.generation = r.u64();
    value.manifest_subscription = r.u64();
    value.catalogue_generation = r.u64();
    r.rows(value.results, smalls::record_snapshot_batch_limit, 25, [&](auto& result) {
        selection(r, result.selection, smalls::profile_record_parameters_limit);
        result.total = r.u32();
        r.rows(result.pages, smalls::record_snapshot_rows_limit / smalls::record_snapshot_page_limit, 20,
            [&](auto& page) {
                read_record_values(r, page);
                r.rows(page.objects, rule_page_cells_limit, 8, [&](auto& object) { object = ObjectHandle::from_ull(r.u64()); });
            });
    });
    Writer check{{}, {0, information_records_bytes_limit}, {0, information_records_bytes_limit}, true};
    check.owned.add(sizeof(value));
    write(check, value);
}
} // namespace view_wire

} // namespace nw::server

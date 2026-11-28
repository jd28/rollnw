#pragma once

namespace nw::smalls {
struct IArray;
struct Value;

// Synchronous owner-thread reads into owned core.types.AuthoredText records.
// Same-sized 0..16 input arrays; invalid sources/locale/text reject the batch.
Value read_authored_texts(IArray* references, IArray* languages, IArray* feminine);
Value read_authored_names(IArray* objects, IArray* languages, IArray* feminine);
Value read_authored_descriptions(IArray* modules, IArray* languages, IArray* feminine);
// Descriptor lookup: matching 0..128 rows; zero means not exposed. Selectors
// are 1-based indices in this Runtime's immutable source table, never grants.
Value text_read_selectors(IArray* storage, IArray* schemas, IArray* fields);
Value read_authored_fields(IArray* objects, IArray* selectors, IArray* languages, IArray* feminine);
} // namespace nw::smalls

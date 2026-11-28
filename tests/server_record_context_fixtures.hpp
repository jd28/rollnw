#pragma once

namespace record_context_test {
// Alternate-profile records use only core objects and ordinary scalar rows.
constexpr auto hooks = R"(
import core.array as A;
import core.object as O;
import core.replication as R;
type ContextRow { key: int; owner: string; parent: string; };
type RootRow { key: int; owner: string; parent: string; root: string; };
var calls = 0;
var plain_calls = 0;
var root_calls = 0;
var bad = 0;
fn provider_calls(): int { return calls; }
fn plain_provider_calls(): int { return plain_calls; }
fn root_provider_calls(): int { return root_calls; }
fn set_bad(value: int) { bad = value; }
fn contextual_rows(objects: array!(object), arguments: array!(array!(int)), parents: array!(object)): array!(array!(ContextRow)) {
    calls += 1;
    var result: array!(array!(ContextRow)) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var parent = "none";
        if (parents[i] != O.invalid) { parent = O.get_tag(parents[i]); }
        var rows: array!(ContextRow) = {ContextRow {key = arguments[i][0], owner = O.get_tag(objects[i]), parent = parent}};
        A.push(result, rows);
    }
    return result;
}
fn plain_rows(objects: array!(object), arguments: array!(array!(int))): array!(array!(ContextRow)) {
    plain_calls += 1;
    var result: array!(array!(ContextRow)) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var rows: array!(ContextRow) = {ContextRow {key = arguments[i][0], owner = O.get_tag(objects[i]), parent = "plain"}};
        A.push(result, rows);
    }
    return result;
}
fn wrong_parent(objects: array!(object), arguments: array!(array!(int)), parents: array!(int)): array!(array!(ContextRow)) { return {}; }
fn extra_argument(objects: array!(object), arguments: array!(array!(int)), parents: array!(object), extra: int): array!(array!(ContextRow)) { return {}; }
fn excess_context(objects: array!(object), arguments: array!(array!(int)), parents: array!(object), roots: array!(object), extra: object): array!(array!(ContextRow)) { return {}; }
fn root_rows(objects: array!(object), arguments: array!(array!(int)), parents: array!(object), roots: array!(object)): array!(array!(RootRow)) {
    root_calls += 1;
    var result: array!(array!(RootRow)) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var parent = parents[i] == O.invalid ? "none" : O.get_tag(parents[i]);
        var root = roots[i] == O.invalid ? "none" : O.get_tag(roots[i]);
        var rows: array!(RootRow) = {RootRow {key = arguments[i][0], owner = O.get_tag(objects[i]), parent = parent, root = root}};
        A.push(result, rows);
    }
    return result;
}
fn information_records(): array!(R.Records) {
    var context = R.records("context", "contextual_rows", {"key", "owner", "parent"}, {"key"});
    if (bad == 1) { context.source = "wrong_parent"; }
    if (bad == 2) { context.source = "extra_argument"; }
    if (bad == 3) { context.source = "excess_context"; }
    return {context, R.records("parent", "contextual_rows", {"key", "parent"}, {"key"}),
        R.records("plain", "plain_rows", {"key", "owner", "parent"}, {"key"}),
        R.records("root", "root_rows", {"key", "owner", "parent", "root"}, {"key"})};
}
)";
constexpr auto preview_hooks = R"(
import core.array as A;
import core.object as O;
import core.preview as P;
import core.replication as R;
import core.types as T;
type PreviewRow { prepared: bool; total: int; index: int; resource: string; child: string; diagnostic: string; };
var calls = 0;
var saved: array!(P.Context) = {};
fn provider_calls(): int { return calls; }
fn mutate_saved(): bool {
    if (A.len(saved) == 0) { return false; }
    var context = saved[0];
    if (A.len(context.diagnostics) == 0) { return false; }
    context.diagnostics[0] = "changed";
    return context.diagnostics[0] == "changed";
}
fn preview_rows(objects: array!(object), arguments: array!(array!(int)), parents: array!(object),
    roots: array!(object), previews: array!(P.Context)): array!(array!(PreviewRow)) {
    calls += 1;
    saved = previews;
    var output: array!(array!(PreviewRow)) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var context = previews[i];
        var rows: array!(PreviewRow) = {};
        if (A.len(context.objects) == 0) {
            A.push(rows, PreviewRow {prepared = context.prepared, total = context.total, index = -1, diagnostic = context.diagnostic});
        } else {
            for (var j = 0; j < A.len(context.objects); j += 1) {
                var child = context.objects[j] == O.invalid ? "absent" : O.get_tag(context.objects[j]);
                A.push(rows, PreviewRow {prepared = context.prepared, total = context.total, index = j,
                    resource = T.resource_filename(context.resources[j]), child = child, diagnostic = context.diagnostics[j]});
            }
        }
        A.push(output, rows);
    }
    return output;
}
fn information_records(): array!(R.Records) {
    return {R.records("rows", "preview_rows", {"prepared", "total", "index", "resource", "child", "diagnostic"}, {}),
        R.records("summary", "preview_rows", {"prepared", "total"}, {})};
}
)";
} // namespace record_context_test

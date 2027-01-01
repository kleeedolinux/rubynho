#include "rubynho.h"
#include <stdio.h>
#include <string.h>

static const struct {
    const char *source;
    const char *expected;
} cases[] = {
    {"a = [1, 2]; a.deconstruct.equal?(a).to_s", "true"},
    {"h = {a: 1, b: 2}; h.deconstruct_keys([:a]).equal?(h).to_s", "true"},
    {"h = {a: 1}; [h.deconstruct_keys(nil), h.deconstruct_keys(3)].map { |x| x.equal?(h) }.join", "truetrue"},
    {"a = [2, 3, 5]; [a[-3], a[-1], a[-4]].join(':')", "2:5:"},
    {"a = [1, 2, 3, 4]; a[1..-2].join('-')", "2-3"},
    {"a = [1, 2, 3, 4]; a[-3...-1].join('-')", "2-3"},
    {"a = [1, 2, 3]; a[1..1] = a; a.join", "11233"},
    {"[1, 2, 3].zip([4, 5], 6...1000000).join(':')", "1:4:6:2:5:7:3::8"},
    {"a = []; [1, 2].zip([3, 4]) { |x,y| a << x + y }; a.join", "46"},
    {"h = Hash.new(2); h[:a] = h[:a] + 1; h.values_at(:a, :b).join", "32"},
    {"h = Hash.new { |m,k| m[k] = [k] }; h[:a] << 1; [h[:a], h.length].join", "a11"},
    {"[7, 4, 3, 1, 2].sort.join", "12347"},
    {"[7, 4, 3, 1, 2].sort { |a, b| b <=> a }.join", "74321"},
    {"a = [3, 1, 4, 2]; a.sort_by! { |n| -n }; a.join", "4321"},
    {"a = [2, 3, 5]; a.map! { |n| n + 1 }; a.reject! { |n| n == 4 }; a.join", "36"},
    {"a = [1, 2]; b = a; a.concat(a, a); b.join", "121212"},
    {"a = [2, 3]; a.prepend(1).append(4); [a.shift, a.pop, a].join", "1423"},
    {"a = [1]; a[3] = 4; a[-2] = 3; a.join(',')", "1,,3,4"},
    {"[1, [nil, 2, [3]], 4].join(':')", "1::2:3:4"},
    {"[1, [2, 1], nil, 4].flatten.compact.uniq.join", "124"},
    {"a = [[1, 1], [2]]; b = a; a.flatten!; a.uniq!; b.join", "12"},
    {"[[1, 2], [3, 4]].transpose.to_h.values.join", "34"},
    {"[3, 1, 3, 2].intersection([1, 3]).join", "31"},
    {"h = {1 => 'i', 1.0 => 'f'}; [h[1], h[1.0]].join", "if"},
    {"h = {:a => 1, 'a' => 2}; [h[:a], h['a']].join", "12"},
    {"key = 'red'.dup; h = {key => 7}; key << 'dish'; [h['red'], h.key?(key)].join", "7false"},
    {"h = {1 => nil}; [h.fetch(1, 8), h.fetch(2, 9)].join(':')", ":9"},
    {"h = {2 => 1, 1 => 2}; b = h; h.merge!({2 => 3, 4 => 5}); [b.keys, b.values].join", "214325"},
    {"h = {1 => 2, 3 => 4}; h.delete(1); h.store(1, 6); h.to_a.join", "3416"},
};

static const struct {
    const char *source;
    rn_Status expected;
} failures[] = {
    {"[].deconstruct(nil)", RN_ARGUMENT},
    {"{}.deconstruct_keys", RN_ARGUMENT},
    {"{}.deconstruct_keys(nil, nil)", RN_ARGUMENT},
    {"a = []; a.push(a); a.join", RN_ARGUMENT},
    {"a = []; a.push(a); a.flatten", RN_ARGUMENT},
    {"[1].concat(2)", RN_TYPE},
    {"[1] * 100000", RN_LIMIT},
    {"[1].fetch(5)", RN_INDEX},
    {"{}.fetch(:missing)", RN_KEY},
    {"x = [1] * 128; y = [1] * 128; ([x,y] * 100).uniq", RN_LIMIT},
};

int main(void)
{
    rn_Config config = rn_default_config();
    config.instruction_limit = 5000;
    rn_State *L = rn_newstate(&config);
    if (!L) return 1;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        rn_Status status = rn_eval(L, cases[i].source);
        if (status != RN_OK) {
            fprintf(stderr, "%s failed: %s\n", cases[i].source, rn_lasterror(L));
            rn_close(L);
            return 1;
        }
        size_t len = 0;
        const char *got = rn_tolstring(L, -1, &len);
        if (!got || len != strlen(cases[i].expected) || memcmp(got, cases[i].expected, len)) {
            fprintf(stderr, "%s expected '%s', got '%s'\n", cases[i].source,
                    cases[i].expected, got ? got : "(non-string)");
            rn_close(L);
            return 1;
        }
        rn_pop(L, 1);
        rn_gc(L);
    }
    for (size_t i = 0; i < sizeof failures / sizeof failures[0]; ++i) {
        rn_Status status = rn_eval(L, failures[i].source);
        if (status != failures[i].expected || rn_gettop(L) != 0) {
            fprintf(stderr, "%s returned %d: %s\n", failures[i].source,
                    (int)status, rn_lasterror(L));
            rn_close(L);
            return 1;
        }
        rn_clearerror(L);
        rn_gc(L);
    }
    rn_close(L);
    return 0;
}

#include <idc.idc>
static main() {
    auto f, ea;
    auto_wait();
    f = fopen(get_idb_path() + ".functions.tsv", "w");
    fprintf(f, "address\tend_address\tflags\toriginal_name\n");
    for (ea = get_next_func(0); ea != BADADDR; ea = get_next_func(ea)) {
        fprintf(f, "%08X\t%08X\t%08X\t%s\n", ea, get_func_attr(ea, FUNCATTR_END), get_func_attr(ea, FUNCATTR_FLAGS), get_func_name(ea));
    }
    fclose(f);
    qexit(0);
}

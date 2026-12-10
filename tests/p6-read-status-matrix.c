#include <mpi.h>
#include <stdio.h>
#include <string.h>

static int run_case(MPI_File fh, MPI_Datatype filetype, MPI_Datatype memtype,
                    int file_strided, int mem_strided, int offset, int n,
                    int expected, const char *name)
{
    int buf[32], count, errs = 0;
    MPI_Status status;
    for (int i = 0; i < 32; i++) buf[i] = -1;
    MPI_File_set_view(fh, 0, MPI_INT, filetype, "native", MPI_INFO_NULL);
    MPI_File_read_at(fh, offset, buf, mem_strided ? 1 : n, memtype, &status);
    MPI_Get_count(&status, MPI_INT, &count);
    if (count != expected) {
        fprintf(stderr, "%s COUNT %s got=%d expected=%d\n",
                expected == n ? "NORMAL" : "EOF", name, count, expected);
        errs++;
    }
    for (int i = 0; i < expected; i++) {
        int logical = offset + i;
        int physical = file_strided ? (logical / 2) * 3 + logical % 2 : logical;
        if (buf[mem_strided ? 2*i : i] != physical + 1) {
            fprintf(stderr, "DATA %s index=%d\n", name, i);
            errs++;
        }
    }
    printf("CASE %s count=%d expected=%d errors=%d\n", name, count, expected, errs);
    return errs;
}

int main(int argc, char **argv)
{
    MPI_Init(&argc, &argv);
    int rank, errs = 0, total, values[7] = {1,2,3,4,5,6,7};
    MPI_File fh;
    MPI_Info info;
    MPI_Datatype filetype, mem4, mem8;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    char path[128];
    snprintf(path, sizeof(path), "p6-status-%d.dat", rank);
    MPI_Info_create(&info);
    MPI_Info_set(info, "romio_ds_read", "enable");
    MPI_Info_set(info, "ind_rd_buffer_size", "6");
    MPI_File_open(MPI_COMM_SELF, path, MPI_MODE_CREATE | MPI_MODE_RDWR, info, &fh);
    MPI_File_set_errhandler(fh, MPI_ERRORS_ARE_FATAL);
    MPI_File_set_size(fh, 0);
    MPI_File_write_at(fh, 0, values, 7, MPI_INT, MPI_STATUS_IGNORE);
    MPI_File_sync(fh);
    MPI_File_close(&fh);
    MPI_File_open(MPI_COMM_SELF, path, MPI_MODE_RDONLY, info, &fh);
    MPI_File_set_errhandler(fh, MPI_ERRORS_ARE_FATAL);
    MPI_Info actual;
    MPI_File_get_info(fh, &actual);
    char hint[MPI_MAX_INFO_VAL + 1];
    int flag;
    MPI_Info_get(actual, "ind_rd_buffer_size", MPI_MAX_INFO_VAL, hint, &flag);
    if (!flag || strcmp(hint, "6")) {
        fprintf(stderr, "NORMAL buffer hint not honored\n");
        errs++;
    }
    MPI_Info_free(&actual);
    MPI_Type_vector(4, 2, 3, MPI_INT, &filetype);
    MPI_Type_commit(&filetype);
    MPI_Type_vector(4, 1, 2, MPI_INT, &mem4);
    MPI_Type_commit(&mem4);
    MPI_Type_vector(8, 1, 2, MPI_INT, &mem8);
    MPI_Type_commit(&mem8);

    errs += run_case(fh, MPI_INT, mem4, 0, 1, 0, 4, 4, "memory-full");
    errs += run_case(fh, MPI_INT, mem8, 0, 1, 0, 8, 7, "memory-partial");
    errs += run_case(fh, MPI_INT, mem4, 0, 1, 7, 4, 0, "memory-zero");
    errs += run_case(fh, filetype, MPI_INT, 1, 0, 0, 4, 4, "file-full-refill");
    errs += run_case(fh, filetype, MPI_INT, 1, 0, 0, 8, 5, "file-partial-refill");
    errs += run_case(fh, filetype, MPI_INT, 1, 0, 6, 4, 0, "file-zero");
    errs += run_case(fh, filetype, MPI_INT, 1, 0, 4, 2, 1, "single-block-fast");
    errs += run_case(fh, filetype, mem4, 1, 1, 0, 4, 4, "both-full");
    errs += run_case(fh, filetype, mem8, 1, 1, 0, 8, 5, "both-partial");
    errs += run_case(fh, filetype, mem4, 1, 1, 6, 4, 0, "both-zero");

    MPI_File_close(&fh);
    MPI_File_delete(path, MPI_INFO_NULL);
    MPI_Type_free(&filetype);
    MPI_Type_free(&mem4);
    MPI_Type_free(&mem8);
    MPI_Info_free(&info);
    MPI_Allreduce(&errs, &total, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
    MPI_Finalize();
    return total ? 1 : 0;
}

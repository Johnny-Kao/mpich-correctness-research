#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int rc, const char *where)
{
    if (rc != MPI_SUCCESS) {
        fprintf(stderr, "%s returned %d\n", where, rc);
        MPI_Abort(MPI_COMM_WORLD, 2);
    }
}

int main(int argc, char **argv)
{
    int rank, size, errors = 0, total = 0;
    MPI_Init(&argc, &argv);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (size != 2 || argc != 2)
        MPI_Abort(MPI_COMM_WORLD, 3);
    int external = strcmp(argv[1], "external32") == 0;
    const char *path = external ? "ordered-external.dat" : "ordered-native.dat";
    if (rank == 0) {
        FILE *f = fopen(path, "wb");
        if (!f) MPI_Abort(MPI_COMM_WORLD, 4);
        int values[] = {1, 2};
        unsigned char wire[] = {0,0,0,1,0,0,0,2};
        size_t n = external ? fwrite(wire, 1, sizeof wire, f) :
                              fwrite(values, sizeof(int), 2, f);
        if (n != (external ? sizeof wire : 2) || fclose(f) != 0)
            MPI_Abort(MPI_COMM_WORLD, 5);
    }
    MPI_Barrier(MPI_COMM_WORLD);
    MPI_File fh;
    MPI_Status status;
    int value = -1, count = -1;
    check(MPI_File_open(MPI_COMM_WORLD, path, MPI_MODE_RDONLY, MPI_INFO_NULL, &fh), "open");
    check(MPI_File_set_view(fh, 0, MPI_INT, MPI_INT,
                            external ? "external32" : "native", MPI_INFO_NULL), "view");
    check(MPI_File_read_ordered(fh, &value, 1, MPI_INT, &status), "ordered read");
    check(MPI_Get_count(&status, MPI_INT, &count), "count");
    if (value != rank + 1 || count != 1) {
        fprintf(stderr, "%s rank=%d expected=%d got=%d count=%d\n",
                argv[1], rank, rank + 1, value, count);
        errors++;
    }
    check(MPI_File_close(&fh), "close");
    MPI_Allreduce(&errors, &total, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
    MPI_Barrier(MPI_COMM_WORLD);
    if (rank == 0) {
        remove(path);
        printf("%s: %s\n", argv[1], total ? "FAIL" : "PASS");
    }
    MPI_Finalize();
    return total ? 1 : 0;
}

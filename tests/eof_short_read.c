/*
 * P6 regression probe: ROMIO noncontiguous read past EOF reports the full
 * requested byte count instead of what was actually read.
 *
 * Root cause (upstream main cf3f1379):
 *   src/mpi/romio/adio/common/ad_read_str.c:398
 *     MPIR_Status_set_bytes(status, datatype, bufsize);
 *   with the in-code admission:
 *     "This is a temporary way of filling in status. The right way is to
 *      keep track of how much data was actually read ..."
 *
 * The strided read path (noncontig in memory and/or file) always stamps the
 * status with the full logical request size, regardless of EOF. A legal
 * program that reads across EOF therefore sees MPI_Get_count report MORE
 * elements than exist in the file, and the tail of the user buffer holds
 * uninitialized data with no error and no short-count signal.
 *
 * MPI contract: the count in status is the number of basic elements actually
 * read; at EOF it must be less than the requested count.
 *
 * Design: a single rank writes a small contiguous file (4 ints), then reads
 * 10 ints through a NONCONTIGUOUS memory datatype (a strided vector). The
 * noncontig buffer forces ROMIO through ADIOI_GEN_ReadStrided (ad_read_str.c).
 * Only 4 ints exist, so a conforming implementation must report count == 4.
 *
 * RED (buggy main):   count == 10  -> exit 1
 * GREEN (fixed):      count == 4   -> exit 0
 */
#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_INTS 4
#define READ_INTS 10
#define SENTINEL 0x5A5A5A5A

static void check(int rc, const char *where)
{
    if (rc != MPI_SUCCESS) {
        char msg[MPI_MAX_ERROR_STRING];
        int len = 0;
        MPI_Error_string(rc, msg, &len);
        fprintf(stderr, "%s returned %d: %.*s\n", where, rc, len, msg);
        MPI_Abort(MPI_COMM_WORLD, 2);
    }
}

int main(int argc, char **argv)
{
    int rank;
    const char *path = "eof-short-read.dat";

    MPI_Init(&argc, &argv);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);

    /* Only rank 0 participates; the probe is a local ROMIO behavior. */
    if (rank != 0) {
        MPI_Barrier(MPI_COMM_WORLD);
        MPI_Finalize();
        return 0;
    }

    /* Write exactly FILE_INTS ints. */
    {
        FILE *f = fopen(path, "wb");
        if (!f) MPI_Abort(MPI_COMM_WORLD, 4);
        int values[FILE_INTS] = { 10, 20, 30, 40 };
        if (fwrite(values, sizeof(int), FILE_INTS, f) != FILE_INTS || fclose(f) != 0)
            MPI_Abort(MPI_COMM_WORLD, 5);
    }

    /* Noncontiguous memory datatype: READ_INTS blocks of 1 int, stride 2 ints.
     * This forces ROMIO onto the strided read path (ad_read_str.c). */
    MPI_Datatype strided;
    check(MPI_Type_vector(READ_INTS, 1, 2, MPI_INT, &strided), "Type_vector");
    check(MPI_Type_commit(&strided), "Type_commit");

    /* Backing buffer large enough for the strided layout, pre-filled with a
     * sentinel so we can see which slots ROMIO actually wrote. */
    int buf[READ_INTS * 2];
    for (int i = 0; i < READ_INTS * 2; i++)
        buf[i] = SENTINEL;

    MPI_File fh;
    MPI_Status status;
    check(MPI_File_open(MPI_COMM_SELF, path, MPI_MODE_RDONLY, MPI_INFO_NULL, &fh), "open");
    /* Contiguous file view; the noncontig *memory* type drives the strided path. */
    check(MPI_File_set_view(fh, 0, MPI_INT, MPI_INT, "native", MPI_INFO_NULL), "set_view");
    check(MPI_File_read(fh, buf, 1, strided, &status), "read");

    int count = -1;
    check(MPI_Get_count(&status, MPI_INT, &count), "Get_count");
    check(MPI_File_close(&fh), "close");

    /* Count actually-written slots (non-sentinel) as independent evidence. */
    int written = 0;
    for (int i = 0; i < READ_INTS; i++)
        if (buf[i * 2] != SENTINEL)
            written++;

    printf("requested=%d file_has=%d MPI_Get_count=%d written_slots=%d\n",
           READ_INTS, FILE_INTS, count, written);

    int fail = (count != FILE_INTS);
    if (fail)
        fprintf(stderr,
                "FAIL: status reports %d ints read but only %d exist in file "
                "(silent over-report at EOF)\n", count, FILE_INTS);
    else
        printf("PASS: status count clamped to data available at EOF\n");

    remove(path);
    MPI_Type_free(&strided);
    MPI_Barrier(MPI_COMM_WORLD);
    MPI_Finalize();
    return fail ? 1 : 0;
}

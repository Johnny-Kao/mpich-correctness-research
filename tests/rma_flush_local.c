/*
 * P4 regression probe: UCX netmod RMA records a single per-target "need_sync"
 * state with a plain assignment (overwrite), not a monotone upgrade, while the
 * local-completion hook triggers only on an EXACT match.
 *
 * Root cause (upstream main cf3f1379):
 *   src/mpid/ch4/netmod/ucx/ucx_rma.h
 *     ucp_put_nbi() == UCS_INPROGRESS -> need_sync = FLUSH_LOCAL   (async, buffer busy)
 *     ucp_put_nbi() == UCS_OK         -> need_sync = FLUSH         (local done, remote pending)
 *     ... each Put OVERWRITES target_sync[rank].need_sync with '='.
 *   src/mpid/ch4/netmod/ucx/ucx_win.h
 *     MPIDI_UCX_win_need_flush_local(): need_sync == FLUSH_LOCAL   (exact)
 *     rma_target_local_cmpl_hook():     need_sync == FLUSH_LOCAL   (exact)
 *
 * Attack sequence to one target, inside a passive-target epoch:
 *   1. big  MPI_Put  -> ucp_put_nbi returns UCS_INPROGRESS -> need_sync=FLUSH_LOCAL
 *                       (the large transfer is still READING the origin buffer)
 *   2. small MPI_Put -> ucp_put_nbi returns UCS_OK          -> need_sync=FLUSH (overwrite!)
 *   3. MPI_Win_flush_local(target): hook checks need_sync==FLUSH_LOCAL, now it is
 *      FLUSH, so the hook is SKIPPED -> no wait for local completion of the big Put.
 *   4. origin overwrites the big source buffer (MPI says this is legal after
 *      flush_local returned) -> the still-in-flight big Put ships the new bytes.
 *   5. MPI_Win_flush(target) forces remote completion of the corrupted transfer.
 *
 * Target window then holds corrupted data with no error reported anywhere.
 *
 * This is a data race, so corruption is probabilistic; we run many iterations
 * and large payloads to widen the window. ANY corrupted iteration is a RED.
 *
 * Build/run notes: requires ch4:ucx built WITHOUT ch4 shmmods so that even the
 * two same-node ranks route RMA through the UCX netmod (otherwise ch4's posix
 * shm RMA copies memory directly and never exercises ucx_rma.h).
 *
 * RED (buggy main): at least one iteration reports MISMATCH -> exit 1
 * GREEN (fixed):    all iterations clean                    -> exit 0
 */
#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BIG_INTS
#define BIG_INTS  (4 * 1024 * 1024)   /* 16 MiB payload to lengthen the transfer */
#endif
#define ITERS     200
#define GOOD      0x11111111
#define POISON    0xEEEEEEEE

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
    int rank, size;
    MPI_Init(&argc, &argv);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (size != 2) {
        if (rank == 0) fprintf(stderr, "need exactly 2 ranks\n");
        MPI_Abort(MPI_COMM_WORLD, 3);
    }

    const int TARGET = 1;
    const MPI_Aint win_ints = BIG_INTS + 1;   /* big region + 1 slot for the small Put */
    int *winbuf = NULL;
    MPI_Win win;
    check(MPI_Win_allocate((rank == TARGET ? win_ints : 0) * (MPI_Aint) sizeof(int),
                           sizeof(int), MPI_INFO_NULL, MPI_COMM_WORLD, &winbuf, &win),
          "Win_allocate");

    int *big = NULL, small = 0;
    if (rank == 0) {
        big = malloc((size_t) BIG_INTS * sizeof(int));
        if (!big) MPI_Abort(MPI_COMM_WORLD, 4);
    }

    int corrupt_iters = 0;
    long first_bad_index = -1;

    for (int it = 0; it < ITERS; it++) {
        /* Reset target window to a known non-GOOD, non-POISON marker. */
        if (rank == TARGET)
            for (MPI_Aint i = 0; i < win_ints; i++)
                winbuf[i] = 0;
        MPI_Barrier(MPI_COMM_WORLD);

        if (rank == 0) {
            for (int i = 0; i < BIG_INTS; i++)
                big[i] = GOOD;
            small = GOOD;

            check(MPI_Win_lock(MPI_LOCK_EXCLUSIVE, TARGET, 0, win), "lock");

            /* (1) big async Put -> expected UCS_INPROGRESS -> FLUSH_LOCAL */
            check(MPI_Put(big, BIG_INTS, MPI_INT, TARGET, 0, BIG_INTS, MPI_INT, win), "put_big");
            /* (2) small Put to same target -> may return UCS_OK -> FLUSH (overwrite) */
            check(MPI_Put(&small, 1, MPI_INT, TARGET, BIG_INTS, 1, MPI_INT, win), "put_small");

            /* (3) after this, MPI guarantees the origin buffer is reusable */
            check(MPI_Win_flush_local(TARGET, win), "flush_local");

            /* (4) legally reuse the big source buffer */
            for (int i = 0; i < BIG_INTS; i++)
                big[i] = POISON;

            /* (5) force remote completion and close the epoch */
            check(MPI_Win_flush(TARGET, win), "flush");
            check(MPI_Win_unlock(TARGET, win), "unlock");
        }

        MPI_Barrier(MPI_COMM_WORLD);

        if (rank == TARGET) {
            int bad = 0;
            for (MPI_Aint i = 0; i < BIG_INTS; i++) {
                if ((unsigned int) winbuf[i] == POISON) {
                    bad = 1;
                    if (first_bad_index < 0) first_bad_index = (long) i;
                    break;
                }
            }
            if (bad) corrupt_iters++;
        }
        MPI_Barrier(MPI_COMM_WORLD);
    }

    if (rank == TARGET) {
        printf("iters=%d corrupt_iters=%d first_bad_index=%ld payload_ints=%d\n",
               ITERS, corrupt_iters, first_bad_index, BIG_INTS);
        if (corrupt_iters)
            fprintf(stderr,
                    "FAIL: %d/%d iterations saw POISON land in the target window "
                    "-> flush_local did not wait for the big Put (silent RMA corruption)\n",
                    corrupt_iters, ITERS);
        else
            printf("PASS: no iteration observed post-flush_local corruption\n");
    }

    int local_fail = (rank == TARGET) ? (corrupt_iters != 0) : 0;
    int fail = 0;
    MPI_Allreduce(&local_fail, &fail, 1, MPI_INT, MPI_MAX, MPI_COMM_WORLD);

    free(big);
    MPI_Win_free(&win);
    MPI_Finalize();
    return fail ? 1 : 0;
}

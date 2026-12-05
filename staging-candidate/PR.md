# P6 submission text (staging candidate — not yet pushed)

## PR title / fix commit
```
romio: report bytes actually read for noncontiguous reads past EOF
```
fix commit message body:
```
ADIOI_GEN_ReadStrided put the full requested size in the status even when
the read hit end of file, so MPI_Get_count reported more than was read. The
contiguous path already reports the real count (rd_end.c checks this); the
strided path did not. Track the bytes actually read in ADIOI_BUFFERED_READ,
clamp to the file size, and report that. The single-block fast path already
had the right count from ADIO_ReadContig.
```

## test commit
```
test: add test/mpi/io/rd_end_noncontig.c

Companion to rd_end.c: read past end of file through a noncontiguous datatype
and check that MPI_Get_count reports the bytes actually read.
```

## PR body
```
## Pull Request Description

A noncontiguous read past the end of a file reports the wrong count.
ADIOI_GEN_ReadStrided always stores the full requested size in the status
even when the file is shorter, so MPI_Get_count comes back larger than the
file and the rest of the buffer is left undefined, with no error. The
contiguous path already reports only what it read, which is what rd_end.c
checks, but the strided path does not.

For example, with a file of 4 ints read through a strided datatype that asks
for 10: before this change MPI_Get_count returns 10 (six of those ints never
existed, and the tail of the buffer is undefined); after it, it returns 4.

The comment at that line already says it is a temporary fix and that the
bytes actually read should be tracked.

Track the bytes actually read in ADIOI_BUFFERED_READ, clamp to the file size,
and report that. The single-block fast path already had the right count from
ADIO_ReadContig. Added a test next to rd_end.c for the noncontiguous case.

Build and the new test passed in GitHub Actions: <run-url>.

ChatGPT/Claude helped investigate and prepare the patch and test. I reviewed
the changes and the results.

## Author Checklist
* [x] **Provide Description**
* [x] **Commits Follow Good Practice**
* [ ] **Passes All Tests**
* [x] **Contribution Agreement**
```

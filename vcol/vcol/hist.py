"""Equi-width histograms (SPEC section 6, optional record kind 11): the bucket rule, exact bounds on the number of rows in a range, and a recount used by verify."""
import math

import numpy as np

HB = 64


def bucket_of_int(v, lo, hi, nb=HB):
    return ((int(v) - lo) * nb) // (hi - lo + 1)


def buckets_int(a, lo, hi, nb=HB):
    """Bucket numbers of the integer array `a` (int64 values)."""
    d = (a.astype(np.int64).view(np.uint64) - np.uint64(lo & (2 ** 64 - 1)))
    w = hi - lo + 1
    if w <= 1 << 57:
        return ((d * np.uint64(nb)) // np.uint64(w)).astype(np.int64)
    return np.array([(int(x) * nb) // w for x in d], np.int64)


def buckets_float(a, lo, hi, nb=HB):
    t = (a.astype(np.float64) - lo) / (hi - lo)
    u = t * float(nb)
    return np.minimum(u.astype(np.int64), nb - 1)


def recount(phys, is_float, lo, hi, nb=HB):
    """The counts the writer must have stored for the physical values `phys` (None when the values do not fit the record)."""
    a = np.asarray(phys)
    if is_float:
        a = a.astype(np.float64)
        if len(a) and (not np.isfinite(a).all() or float(a.min()) != lo or float(a.max()) != hi):
            return None
        b = buckets_float(a, lo, hi, nb)
    else:
        if len(a) and (int(a.min()) != lo or int(a.max()) != hi):
            return None
        b = buckets_int(a, lo, hi, nb)
    return np.bincount(b, minlength=nb).astype(np.uint64)


def start_int(j, lo, hi, nb=HB):
    """First integer of bucket j (nb gives hi + 1)."""
    w = hi - lo + 1
    return lo + -((-j * w) // nb)


def bounds_int(counts, lo, hi, a, b):
    """(rows certainly in [a, b], rows possibly in [a, b]) for integers a <= b (None: unbounded)."""
    nb = len(counts)
    a = lo if a is None or a < lo else a
    b = hi if b is None or b > hi else b
    if a > b:
        return 0, 0
    ja, jb = bucket_of_int(a, lo, hi, nb), bucket_of_int(b, lo, hi, nb)
    high = int(counts[ja:jb + 1].sum())
    low = 0
    for j in range(ja, jb + 1):
        if start_int(j, lo, hi, nb) >= a and start_int(j + 1, lo, hi, nb) - 1 <= b:
            low += int(counts[j])
    return low, high


def bounds_float(counts, lo, hi, a, b):
    """The same for doubles (a bucket next to the ends of the range counts as only possibly inside: the bucket rule is double arithmetic)."""
    nb = len(counts)
    if (a is not None and a > hi) or (b is not None and b < lo) or (a is not None and b is not None and a > b):
        return 0, 0
    ja = 0 if a is None or a <= lo else int(buckets_float(np.array([a]), lo, hi, nb)[0])
    jb = nb - 1 if b is None or b >= hi else int(buckets_float(np.array([b]), lo, hi, nb)[0])
    high = int(counts[max(0, ja - (a is not None and a > lo)):min(nb, jb + 2 if (b is not None and b < hi) else nb)].sum())
    first = 0 if a is None or a <= lo else ja + 1
    last = nb - 1 if b is None or b >= hi else jb - 1
    low = int(counts[first:last + 1].sum()) if first <= last else 0
    return low, high

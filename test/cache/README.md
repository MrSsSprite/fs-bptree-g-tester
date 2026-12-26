# Node Cache Test
This unit tests the node cache mechanism — pool allocation, hash table lookup,
reference counting, FIFO eviction, dirty-node flush, and cache-full handling.

After building, run `python3 test/adversaries/check.py cache` to check
that bad capacity metadata, a falsely successful flush, an incorrect
zero-index error and a retained reference each fail the intended case.
The explicit flush check reads packed bytes before eviction or close.
The capacity probe fetches a valid displaced node after releasing a pin.

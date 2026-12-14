# Glossary

The words this repository uses with one meaning each. Code, docs and reviews use these terms; the ones under _Avoid_ are ambiguous here.

**Slot**: one entry of the ring: a `sequence` atomic plus uninitialised storage for one `T`, aligned to a cache line.

**Sequence**: a slot's counter. It tells a producer the slot is free for its lap, or tells a consumer the slot holds a value for its lap.

**Lap**: one pass of an index around the ring. Position `p` is on lap `p / Capacity`.

**Reservation**: a successful compare-exchange on the enqueue or dequeue index. The thread now owns that slot until it publishes or releases it.

**Publication**: the producer's store of the slot's sequence after constructing the value. It must be a `release` store so the consumer's `acquire` load sees the constructed value. The mutation check weakens exactly this store.

**Release (of a slot)**: the consumer's store that hands an emptied slot back to producers on the next lap.

**Failed try**: `try_push` or `try_pop` returning false. It means "not available now", never "the queue is globally full or empty". See [product verification](docs/product-verification.md#what-the-mpmc-queue-guarantees).

**Progress contract**: what each queue promises about successful operations while another thread is paused. The SPSC queue lets either side progress past a paused peer; the MPMC queue does not let consumers skip an unpublished slot.

**Mutant**: a build with one deliberate defect, used to prove the tests can fail. **Killed** means the tests failed for the intended reason; **survived** means they passed.

**Check**: one named entry in `tools/verify.py` with a stated claim and a stated limit.

_Avoid_: "lock-free" for the MPMC queue as a whole. Its atomics are lock-free; its progress guarantee is weaker. Say "non-blocking try API" or name the progress contract.

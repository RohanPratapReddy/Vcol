# GPU and other kernels

Faster work with the hardware that is there.

> **Status:** draft for version 0.0.0. Reading onto an NVIDIA card was tested by the project on one card; nothing here was run again for this page.

## What is supported

| | State |
|---|---|
| Reading columns into the memory of an NVIDIA card | tested on one card |
| Reading into the memory of cards through Vulkan (AMD, Intel) | written, switched off until it was tested on a real card |
| Intel QAT for compression | written, switched off until it was tested |
| Apple Metal | an experiment in the tests |

Everything works without a card. The results are the same.

## Switching it on

You ask for it at the call; nothing uses a card by itself. In Python with PyTorch:

```python
with VColio("points.vcol") as t:
    y = t.to_cuda("y")                       # a tensor on the card
    y, mask = t.to_cuda("y", mask=True)      # mask is False where the value is null
```

The memory belongs to PyTorch. In C the caller provides the memory: `w5set_card_ask` and `w5set_card_read` in [tables](../reference/c-api/tables.md). Hardware that was not tested needs `VCOL_UNTESTED=vulkan` or `VCOL_UNTESTED=qat`.

## Checking results

Compare with the processor: `(t.to_cuda("y").cpu().numpy() == t.to_numpy("y")).all()`.

## Limits

- Numbers, times, decimals, codes of labels, and arrays of one shape. No texts.
- Small columns are faster on the processor, because of the way to the card.
- Columns with nulls need `mask=True`.

---

[Back to the overview](README.md)

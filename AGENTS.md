# Schema changes

- A history or live format change bumps the schema version and adds a conversion from the previous version only, `v(n-1)` to `v(n)`. Keep every earlier conversion. Skip a step only when a stepwise conversion cannot keep the data.

# Refactoring

- Refactors must add zero production runtime cost. Do not trade CPU work, allocations, memory, I/O, or startup loading for cleaner structure.
- Check optimized AMD64, ARM64, and ARMv6 code plus browser allocations and production assets when those paths change.
- Correctness tests alone do not establish runtime neutrality. State any unverified performance impact explicitly.

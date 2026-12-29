## Summary

What does this change do and why?

## Type

- [ ] Bug fix
- [ ] Feature / compatibility improvement
- [ ] Documentation / build / CI only
- [ ] Refactor

## Testing

Describe the exact commands and results (link a green GitHub Actions run if available):

```bash
make
make unit
make test
```

If Android or 32-bit code changed, state which emulator API levels / ABIs were tested.

## Checklist

- [ ] Builds with `-Wall -Wextra -Werror -Wdeprecated-declarations` using Clang/LLD
- [ ] Added or updated a regression test
- [ ] Updated README / docs if behavior or compatibility changed
- [ ] No code copied from proot, tawcroot or proot-distro (clean-room)
- [ ] No generated build artifacts committed

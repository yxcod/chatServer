# Backend development conventions

## 全信共享开发记忆

开工先读 [共享开发记忆](../全信-AI共享开发记忆.md) 末尾的任务记录。修改前登记范围，完成或暂停时按同一编号追加结果。只读咨询无需登记。独立检出时优先使用原工作区 `/Users/mac/code/全信-AI共享开发记忆.md`。无法访问时说明情况并提供可追加的交接记录。

## Database models

- Every new database table must have a corresponding C++ `*Model` class in
  this repository.
- A model must cover every persisted column, using types compatible with the
  MySQL schema.
- DAO classes map database rows to models and return models or collections of
  models. DAOs must not assemble HTTP JSON responses.
- Service classes validate business input and serialize models into API JSON.
- New source or header files must also be registered in `ChatServer.vcxproj`
  and `ChatServer.vcxproj.filters` so Visual Studio builds include them.

## Windows C++ compatibility

- Target Visual Studio Release x64 with the checked-in project settings.
  Windows headers can arrive indirectly and define function-like `min` and
  `max` macros. The preprocessor sees `max(` even in `std::max(a, b)`.
  A macOS build can miss this failure (see `bc7ec87`, both arena timers in
  `ChatManageController.cpp`, and `ba9085e`).
- Write `(std::max)(a, b)`, `(std::min)(a, b)` and
  `(std::numeric_limits<T>::max)()` (likewise for `min`). Parenthesize the
  function name, including in nested calls. Keep the appropriate standard
  headers. Avoid relying on include order or a temporary `/DNOMINMAX` flag.
- Before committing C++ changes, stage new files and run
  `sh tests/windows_minmax.sh` from the repository root. Review any flagged
  additions, including headers. For a branch check, pass its base commit.
  Inspect calls split across lines manually. When Windows is available,
  rebuild Release x64 without local overrides and report what was verified.

## Backend delivery

- The backend is compiled on another computer. Whenever a task changes backend
  code, run the relevant checks, commit the task's backend changes and push
  them to origin before finishing. Include the tests and build files needed
  on the other computer. Leave unrelated work untouched.
- Verify the remote branch contains the commit and report the branch and
  short commit ID. If the push fails, report what remains local and why.

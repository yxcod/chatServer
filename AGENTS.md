# Backend development conventions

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

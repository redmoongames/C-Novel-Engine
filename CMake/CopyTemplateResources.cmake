if(NOT source OR NOT destination)
  message(FATAL_ERROR "Pass the source and destination directories with -D")
endif()

file(COPY "${source}/" DESTINATION "${destination}"
  PATTERN ".git" EXCLUDE
  PATTERN ".cnovels" EXCLUDE
  PATTERN ".cnovels-create-*" EXCLUDE
  PATTERN "Output" EXCLUDE
  PATTERN "CMakeFiles" EXCLUDE
  PATTERN "CMakeCache.txt" EXCLUDE
  PATTERN "cmake_install.cmake" EXCLUDE
  PATTERN "build.ninja" EXCLUDE
  PATTERN ".ninja_deps" EXCLUDE
  PATTERN ".ninja_log" EXCLUDE
  PATTERN "__pycache__" EXCLUDE
  PATTERN ".pytest_cache" EXCLUDE
  PATTERN ".venv" EXCLUDE
  PATTERN "*.pyc" EXCLUDE
  PATTERN "*.pyo" EXCLUDE
  PATTERN ".DS_Store" EXCLUDE
  PATTERN "__MACOSX" EXCLUDE
  PATTERN "Thumbs.db" EXCLUDE
  PATTERN "[Dd]esktop.ini" EXCLUDE
  PATTERN "*.swp" EXCLUDE
  PATTERN "*.swo" EXCLUDE
  PATTERN "*~" EXCLUDE)

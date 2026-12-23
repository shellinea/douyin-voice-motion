$vc='C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
New-Item -Force -ItemType Directory build-test/freertos | Out-Null
Copy-Item tests/portmacro.h build-test/freertos/
'' | Set-Content build-test/freertos/FreeRTOS.h -Encoding ascii
cmd /c "call `"$vc`" >nul && cl /nologo /std:c11 /Icomponents/qmsd_motor/include /Ibuild-test /Fobuild-test\ /Fe:build-test\test.exe tests\rhythm.c components\qmsd_motor\mouth_rhythm.c && build-test\test.exe"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmd /c "call `"$vc`" >nul && cl /nologo /std:c11 /Icomponents/qmsd_motor/include /Ibuild-test /Fobuild-test\ /Fe:build-test\brow.exe tests\brow.c components\qmsd_motor\mouth_rhythm.c && build-test\brow.exe"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmd /c "call `"$vc`" >nul && cl /nologo /std:c11 /Icomponents/qmsd_motor/include /Ibuild-test /Fobuild-test\ /Fe:build-test\listen.exe tests\listen.c components\qmsd_motor\listen_rhythm.c && build-test\listen.exe"
exit $LASTEXITCODE

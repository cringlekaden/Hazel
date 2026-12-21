"""Logical/native gameplay contracts plus bounded application/package smoke."""
import hazel as hz
from internal import dotnet

GAMES=('Platformer','EndlessRunner','Tutorial')

def model_tests(configuration):
    from internal.build_managed import build
    build(configuration, 'ExampleGameTests')
    sdk = dotnet.sdk_path(hz.ROOT)
    application = hz.binaries(configuration)/'ExampleGameTests/ExampleGameTests.dll'
    hz.run([dotnet.executable(sdk, hz.SYSTEM), application], env=dotnet.environment(sdk, hz.ROOT/'build'))


def game_tests(configuration, profile, packages, output):
    hz.yaml_tools()
    if hz.SYSTEM == 'macos':
        from macos.qualification import games
        return games(configuration, profile, packages, output)
    if packages:
        raise RuntimeError('Packaged game execution requires Apple Silicon macOS with Metal 4')
    model_tests(configuration)
    print('Managed game tests completed. Graphics are temporarily unavailable on this platform.')

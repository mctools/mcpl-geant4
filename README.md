mcpl-geant4
===========

This package facilitates the usage of Monte Carlo Particle Lists ( MCPL,
https://mctools.github.io/mcpl/ ) files with Geant4.

Usage in Geant4 (C++) code
--------------------------

The interface between MCPL and Geant4 consists of two classes:

* `MCPLG4InputMgr` generates the primary particles of events from the particles
  in an existing MCPL file (one particle per event).
* `G4MCPLWriter` is a sensitive detector, which captures the state of particles
  entering one or more volumes of the simulation geometry and writes them to a
  new MCPL file.

mcpl-geant4 requires Geant4 11.3 or later, MCPL 3.0.0 or later, and C++17. Both
classes work with single-threaded and multi-threaded run managers, like the one
which `G4RunManagerFactory::CreateRunManager()` gives by default. The header
files `MCPLGeant4/MCPLG4InputMgr.hh` and `MCPLGeant4/G4MCPLWriter.hh` describe
all methods.

### Reading particles from an MCPL file

```cpp
//In main(), before the action initialization is given to the run manager:
MCPLG4InputMgr inputMgr( "input.mcpl" );
inputMgr.SetFilter( []( const MCPLG4InputMgr::Particle& p )
                    { return p.ekin < 1*CLHEP::eV; } );//(optional)

//In Build() of your G4VUserActionInitialization:
SetUserAction( inputMgr.CreateGenerator() );

//In main(), after rm->Initialize():
rm->BeamOn( inputMgr.NumberOfEvents() );
```

Event number k uses the k-th particle of the file which is not ignored, also
with several threads (the generators of all threads share the reading of the
file) and several runs (each run continues where the previous one stopped). So
each particle is used exactly once. `NumberOfEvents()` gives the exact number
of events with particles left, for `BeamOn()`.

The optional settings, which must be made before `CreateGenerator()` and
`NumberOfEvents()` are called:

* `SetParticleRange(skip,limit)` uses only a range of the particles in the
  file, for instance for short test runs, or to split a big file over several
  jobs. Skipping is fast in uncompressed files, so keep files which are split
  over many jobs uncompressed.
* `SetFilter(...)` adds a function deciding which particles are used.
* `SetModifier(...)` adds a function changing the particles before Geant4 uses
  them.
* `SetPDGCodeZero(...)` decides what particles with PDG code 0 become
  (ignored by default, or geantinos).

The filter and the modifier get the particles in Geant4 types and units,
including their userflags and their per-particle userdata (whose fields are
obtained with `UserdataField()`).

### Writing particles to an MCPL file

Create the `G4MCPLWriter` in `ConstructSDandField()` of your detector
construction, register it with `G4SDManager::GetSDMpointer()->AddNewDetector()`
(which also deletes it at the end, which finishes the output file), and attach
it to its logical volume(s), for instance with `SetSensitiveDetector()`. The
writer refuses to start if the .mcpl or the .mcpl.gz file of the output name
already exists.

In multi-threaded runs, each worker thread writes its own part file, and the
parts are merged into the output file when the run manager is deleted.

### Migrating from G4MCPLGenerator

`MCPLG4InputMgr` replaces the class `G4MCPLGenerator` of mcpl-geant4 0.1.0 and
earlier:

* `new G4MCPLGenerator(file)` becomes one `MCPLG4InputMgr inputMgr(file)` and
  `inputMgr.CreateGenerator()` in `Build()` of your
  `G4VUserActionInitialization`.
* Overrides of `UseParticle` and `ModifyParticle` become functions given to
  `SetFilter` and `SetModifier` (for instance lambdas), working on
  `MCPLG4InputMgr::Particle` in Geant4 units.
* `SetPDGCodeZeroAsGeantino()`, `SetPDGCodeZeroAsChargedGeantino()`, and
  `SetPDGCodeZeroIgnored()` become `SetPDGCodeZero()` with
  `MCPLG4InputMgr::PDGCodeZero::Geantino`, `ChargedGeantino`, or `Ignore`.
* `BeamOn()` with a very large number of events becomes
  `BeamOn( inputMgr.NumberOfEvents() )`.

Usage Examples
--------------

Two complete usage examples along with the necessary CMake code is provided in
the mcpl-geant4 repository at:

* https://github.com/mctools/mcpl-geant4/tree/main/example_write
* https://github.com/mctools/mcpl-geant4/tree/main/example_read

Installation and Configuration
------------------------------

To use the MCPL-Geant4 bindings, one must:

1. Install MCPL (3.0.0 or later) and Geant4 (11.3 or later). Although it is
   possible to build both projects manually, it should be noted that both are
   available on conda-forge. If not using conda, note that MCPL is also
   available on PyPI, so assuming Geant4 has already been installed in another
   manner, it might be possible to simply complete the setup by a
   `pip install mcpl`.
2. Install mcpl-geant4. This can be done by `pip install mcpl-geant4`,
   or alternatively by cloning the repository at
   https://github.com/mctools/mcpl-geant4 and setting the CMake
   variable `MCPLGeant4_DIR` to point at the `src/mcpl_geant4/cmake`
   subdir of the cloned repo.
3. Edit your projects CMakeLists.txt to add a `find_package(MCPLGeant4)`
   statement, and adding the `MCPLGeant4::MCPLGeant4` target as a
   dependency of the Geant4 application you are building.
4. Edit your C++ code and include the header file(s)
   `MCPLGeant4/G4MCPLWriter.hh` and/or `MCPLGeant4/MCPLG4InputMgr.hh` as
   needed. Then use the corresponding classes in your Geant4 code as described
   above.

Scientific reference
--------------------

A substantial effort went into developing MCPL. If you use it for your work, we
would appreciate it if you would use the following reference in your work:

T. Kittelmann, et al., Monte Carlo Particle Lists: MCPL, Computer Physics
Communications, Volume 218, September 2017, Pages 17-42, ISSN 0010-4655,
https://doi.org/10.1016/j.cpc.2017.04.012

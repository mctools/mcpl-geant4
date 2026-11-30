
////////////////////////////////////////////////////////////////////////////////
//                                                                            //
//  This file is part of MCPL (see https://mctools.github.io/mcpl/)           //
//                                                                            //
//  Copyright 2015-2025 MCPL developers.                                      //
//                                                                            //
//  Licensed under the Apache License, Version 2.0 (the "License");           //
//  you may not use this file except in compliance with the License.          //
//  You may obtain a copy of the License at                                   //
//                                                                            //
//      http://www.apache.org/licenses/LICENSE-2.0                            //
//                                                                            //
//  Unless required by applicable law or agreed to in writing, software       //
//  distributed under the License is distributed on an "AS IS" BASIS,         //
//  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  //
//  See the License for the specific language governing permissions and       //
//  limitations under the License.                                            //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

#include "MCPLGeant4/G4MCPLWriter.hh"
#include "G4Track.hh"
#include "G4Event.hh"
#include "G4EventManager.hh"
#include "G4MTRunManager.hh"
#include "G4PrimaryVertex.hh"
#include "G4Run.hh"
#include "G4RunManager.hh"
#include "G4SDManager.hh"
#include "G4StateManager.hh"
#include "G4Threading.hh"
#include "G4VStateDependent.hh"
#include <cmath>
#include <exception>
#include <filesystem>
#include <sstream>

namespace {
  bool G4MCPLWriter_pathexists( const std::string& path )
  {
    std::error_code ec;
    return std::filesystem::exists( std::filesystem::symlink_status( path, ec ) );
  }
  //File names without directories, for messages:
  std::string G4MCPLWriter_basename( const std::string& path )
  {
    return std::filesystem::path( path ).filename().string();
  }
  bool G4MCPLWriter_endswith( const std::string& s, const std::string& suffix )
  {
    return ( s.size() >= suffix.size()
             && s.compare( s.size() - suffix.size(), suffix.size(), suffix ) == 0 );
  }
  [[noreturn]] void G4MCPLWriter_fatal( const char * where, const char * code,
                                        const std::string& msg )
  {
    G4Exception( where, code, FatalException, msg.c_str() );
    std::terminate();//(not reached, since FatalException aborts)
  }
  //Calls f, turning errors from MCPL into G4Exceptions:
  template<class F>
  void G4MCPLWriter_try( const char * where, F&& f )
  {
    try {
      f();
    } catch ( std::exception& e ) {
      G4MCPLWriter_fatal( where, "G4MCPLWriter06", e.what() );
    }
  }
}

//Follows the state of Geant4 (in the thread of the writer): at the end of each
//run it adds the number of events of the run to m_nevts_geant4, and when the
//run manager is deleted (which starts with the Quit state, before the
//sensitive detectors are deleted) it checks that the writer is registered with
//the G4SDManager and active. The user flags are also decided at the start of
//each run and at the Quit state, so that threads without events in
//multi-threaded runs write the same header as the other threads:
class G4MCPLWriter::StateObserver : public G4VStateDependent {
public:
  StateObserver( G4MCPLWriter * w ) : m_w(w) {}
  //The G4StateManager deletes its observers when it is deleted itself, which
  //can happen before the writer is deleted:
  ~StateObserver() override
  {
    if ( m_w )
      m_w->m_observer = nullptr;
  }
  void Detach() { m_w = nullptr; }
  G4bool Notify( G4ApplicationState cur ) override
  {
    if ( !m_w )
      return true;
    //(called before the state changes to cur):
    const G4ApplicationState prev = G4StateManager::GetStateManager()->GetCurrentState();
    if ( cur == G4State_GeomClosed && prev == G4State_Idle ) {
      m_w->DecideUserFlags();
    } else if ( cur == G4State_Idle
                && ( prev == G4State_GeomClosed || prev == G4State_EventProc ) ) {
      auto rm = G4RunManager::GetRunManager();
      const G4Run * run = ( rm ? rm->GetCurrentRun() : nullptr );
      if ( run && run->GetNumberOfEvent() > 0 )
        m_w->m_nevts_geant4 += (std::uint64_t)run->GetNumberOfEvent();
    } else if ( cur == G4State_Quit && !m_w->m_checked_at_quit ) {
      m_w->m_checked_at_quit = true;
      m_w->DecideUserFlags();
      auto sdm = G4SDManager::GetSDMpointerIfExist();
      m_w->m_registered_at_quit
        = ( sdm && sdm->FindSensitiveDetector( m_w->GetFullPathName(), false ) == m_w );
      m_w->m_active_at_quit = m_w->isActive();
    }
    return true;
  }
private:
  G4MCPLWriter * m_w;
};

G4MCPLWriter::G4MCPLWriter( const G4String& outputFile,
                            const G4String& name )
  : G4VSensitiveDetector(name)
{
  const char * where = "G4MCPLWriter::G4MCPLWriter()";
  //Names ending in .mcpl.gz give compressed files (written uncompressed and
  //compressed when closed), names ending in .mcpl give .mcpl files, and other
  //names get .mcpl appended:
  std::string base( outputFile );
  if ( G4MCPLWriter_endswith( base, ".mcpl.gz" ) ) {
    m_gzip = true;
    base.resize( base.size() - 8 );
  } else if ( G4MCPLWriter_endswith( base, ".gz" ) ) {
    G4MCPLWriter_fatal( where, "G4MCPLWriter02", "The name of a compressed output file"
                        " must end with \".mcpl.gz\": \""
                        + G4MCPLWriter_basename( base ) + "\"." );
  } else if ( G4MCPLWriter_endswith( base, ".mcpl" ) ) {
    base.resize( base.size() - 5 );
  }
  m_filename = base + ".mcpl";
  const std::string filename_gz = base + ".mcpl.gz";
  const std::string requested = ( m_gzip ? filename_gz : m_filename );

  //In multi-threaded runs, the sensitive detectors are created in the master
  //thread and in each worker thread. The writer of each worker thread writes
  //its own part file, and the writer of the master thread merges them into the
  //output file when it is deleted (after the writers of the worker threads):
  int nthreads = 0;
  if ( G4Threading::IsMultithreadedApplication() ) {
    auto mrm = G4MTRunManager::GetMasterRunManager();
    nthreads = ( mrm ? mrm->GetNumberOfThreads() : 0 );
    if ( nthreads < 1 )
      G4MCPLWriter_fatal( where, "G4MCPLWriter07", "Could not determine the number of threads." );
    m_mode = ( G4Threading::IsMasterThread() ? Mode::Master : Mode::Worker );
    for ( int i = 0; i < nthreads; ++i ) {
      std::ostringstream ss;
      ss << base << ".part" << i << ".mcpl";
      m_partnames.push_back( ss.str() );
    }
  }

  //Refuse existing files right away, rather than when the file is closed. Both
  //the .mcpl and the .mcpl.gz file are checked, whichever was requested (the
  //master thread checks the part files of the worker threads as well):
  if ( m_mode != Mode::Worker ) {
    std::vector<std::pair<std::string,std::string>> checks;//(file, description)
    checks.emplace_back( requested, "" );
    checks.emplace_back( m_gzip ? m_filename : filename_gz, "" );
    if ( m_mode == Mode::Master ) {
      for ( auto& pn : m_partnames ) {
        checks.emplace_back( pn, " (a part file of multi-threaded runs)" );
        checks.emplace_back( pn + ".gz", " (a part file of multi-threaded runs)" );
      }
    }
    for ( auto& c : checks ) {
      if ( !G4MCPLWriter_pathexists( c.first ) )
        continue;
      std::ostringstream problem;
      if ( c.first == requested )
        problem << "The output file \"" << G4MCPLWriter_basename( requested )
                << "\" already exists.";
      else
        problem << "The output file \"" << G4MCPLWriter_basename( requested )
                << "\" can not be written, since \"" << G4MCPLWriter_basename( c.first )
                << "\"" << c.second << " already exists.";
      G4MCPLWriter_fatal( where, "G4MCPLWriter02", problem.str() );
    }
  }

  if ( m_mode == Mode::Master )
    return;//no file of its own

  std::string fn = m_filename;
  if ( m_mode == Mode::Worker ) {
    const int ithread = G4Threading::G4GetThreadId();
    if ( ithread < 0 || ithread >= nthreads )
      G4MCPLWriter_fatal( where, "G4MCPLWriter07", "The thread number is outside the"
                          " range of threads (the number of threads must not change"
                          " after the writers are created)." );
    fn = m_partnames.at( ithread );
  }
  G4MCPLWriter_try( where, [&]()
  {
    m_out = std::make_unique<mcpl::MCPLOutFile>( fn );
    std::stringstream tmp;
    tmp << "G4MCPLWriter [" << name <<"]";
    m_out->set_srcname( tmp.str() );
    //Statistics of the simulated events, as stat:sum values (they are added
    //up when files are merged). Space for them is reserved here, and the
    //values are set when the file is closed:
    m_out->add_comment( "G4MCPLWriter stat:sum values : geant4_nevts is the"
                        " number of simulated events, initial_geant4_weights is"
                        " the sum of the weights of their primary particles" );
    m_out->reserve_stat_sum( "geant4_nevts" );
    m_out->reserve_stat_sum( "initial_geant4_weights" );
  } );

  m_observer = new StateObserver( this );
}

G4MCPLWriter::~G4MCPLWriter()
{
  const char * where = "G4MCPLWriter::~G4MCPLWriter()";
  if ( m_observer ) {
    m_observer->Detach();
    delete m_observer;
  }
  if ( m_mode == Mode::Master ) {
    //The writers of the worker threads have closed their part files. All
    //worker threads are started at the first BeamOn, so either all of them
    //wrote a part file, or none did (when there was no BeamOn):
    const std::string requested
      = G4MCPLWriter_basename( m_gzip ? m_filename + ".gz" : m_filename );
    std::vector<std::string> missing;
    for ( auto& pn : m_partnames )
      if ( !G4MCPLWriter_pathexists( pn ) )
        missing.push_back( pn );
    if ( missing.size() == m_partnames.size() ) {
      std::ostringstream msg;
      msg << "No worker thread wrote a part file, so the output file \""
          << requested << "\" is not written.";
      G4Exception( where, "G4MCPLWriter08", JustWarning, msg.str().c_str() );
      return;
    }
    if ( !missing.empty() ) {
      std::ostringstream msg;
      msg << "The output file \"" << requested << "\" can not be written, since"
          << " the part file" << ( missing.size() > 1 ? "s" : "" );
      for ( std::size_t i = 0; i < missing.size(); ++i )
        msg << ( i ? ( i + 1 == missing.size() ? ( missing.size() > 2 ? ", and" : " and" ) : "," ) : "" )
            << " \"" << G4MCPLWriter_basename( missing[i] ) << "\"";
      msg << " of multi-threaded runs " << ( missing.size() > 1 ? "are" : "is" )
          << " missing. As a precaution, the existing part files are not removed.";
      G4MCPLWriter_fatal( where, "G4MCPLWriter09", msg.str() );
    }
    G4MCPLWriter_try( where, [&]()
    {
      mcpl::merge_files( m_filename, m_partnames ).close();
      for ( auto& pn : m_partnames )
        std::filesystem::remove( pn );
    } );
  } else {
    //The number of events is the one from Geant4. The weights are only known
    //if Initialize saw all of these events:
    double nevts = (double)m_nevts_geant4;
    double sumweights = m_sumweights;
    if ( m_nevts != m_nevts_geant4 ) {
      std::ostringstream msg;
      if ( m_nevts > m_nevts_geant4 ) {
        //Should not happen, but then the number of events is not reliable:
        msg << "The writer saw " << m_nevts << " events, but Geant4 reported only "
            << m_nevts_geant4 << ", so geant4_nevts and";
        nevts = -1.0;
      } else {
        msg << "Geant4 simulated " << m_nevts_geant4 << " events, but only "
            << m_nevts << " of them reached the writer ("
            << ( m_checked_at_quit && !m_registered_at_quit
                 ? "it is not registered with the G4SDManager"
                 : ( m_checked_at_quit && !m_active_at_quit
                     ? "it is inactive"
                     : "it was inactive during part of the simulation" ) )
            << "), so";
      }
      msg << " initial_geant4_weights " << ( nevts < 0.0 ? "are" : "is" )
          << " stored as \"not available\" (using the special value -1).";
      G4Exception( where, "G4MCPLWriter04", JustWarning, msg.str().c_str() );
      sumweights = -1.0;
    }
    //MCPL only accepts stat:sum values that are not negative, or -1 for "not
    //available":
    if ( sumweights != -1.0 && ( !std::isfinite( sumweights ) || sumweights < 0.0 ) ) {
      std::ostringstream msg;
      msg << "The sum of the primary weights is "
          << ( std::isfinite( sumweights ) ? "negative" : "not a finite number" )
          << " (" << sumweights << "), so initial_geant4_weights is stored as"
          << " \"not available\" (using the special value -1).";
      G4Exception( where, "G4MCPLWriter03", JustWarning, msg.str().c_str() );
      sumweights = -1.0;
    }
    G4MCPLWriter_try( where, [&]()
    {
      //(-1, "not available", is what reserve_stat_sum stores):
      for ( auto& kv : { std::make_pair( "geant4_nevts", nevts ),
                         std::make_pair( "initial_geant4_weights", sumweights ) } ) {
        if ( kv.second == -1.0 )
          m_out->reserve_stat_sum( kv.first );
        else
          m_out->add_stat_sum( kv.first, kv.second );
      }
      m_out->close();
    } );
    m_out.reset();
    if ( m_mode == Mode::Worker )
      return;//(the master thread compresses the merged file)
  }
  if ( m_gzip ) {
    try {
      mcpl::gzip_file( m_filename );
    } catch ( std::exception& ) {
      std::ostringstream msg;
      msg << "The output file \"" << G4MCPLWriter_basename( m_filename + ".gz" )
          << "\" could not be compressed, so it is left uncompressed as \""
          << G4MCPLWriter_basename( m_filename ) << "\".";
      G4Exception( where, "G4MCPLWriter05", JustWarning, msg.str().c_str() );
    }
  }
}

G4bool G4MCPLWriter::ProcessHits(G4Step * step,G4TouchableHistory*)
{
  //Only consider particle steps originating at the boundary
  //of the monitored volume:
  if ( step->GetPreStepPoint()->GetStepStatus() != fGeomBoundary )
    return false;

  //Store the state at the beginning of the step, but avoid
  //particles taking their very first step (this would double-
  //count secondary particles created at the volume edge):
  if ( step->GetTrack()->GetCurrentStepNumber() > 1 )
    StorePreStep(step);

  //Tell Geant4 to stop further tracking of the particle:
  Kill(step);
  return true;
}

//(The writer of the master thread in multi-threaded runs has no file of its
//own, so these do nothing there):

void G4MCPLWriter::AddComment( const G4String& comment )
{
  if ( m_out )
    G4MCPLWriter_try( "G4MCPLWriter::AddComment()", [&]() { m_out->add_comment( comment ); } );
}

void G4MCPLWriter::AddData( const G4String& dataKey, size_t dataLength, const char* data )
{
  if ( m_out )
    G4MCPLWriter_try( "G4MCPLWriter::AddData()",
                      [&]() { m_out->add_blob( dataKey, data, dataLength ); } );
}

void G4MCPLWriter::EnableDoublePrecision()
{
  if ( m_out )
    G4MCPLWriter_try( "G4MCPLWriter::EnableDoublePrecision()",
                      [&]() { m_out->enable_doubleprec(); } );
}

void G4MCPLWriter::EnablePolarisation()
{
  if ( m_out )
    G4MCPLWriter_try( "G4MCPLWriter::EnablePolarisation()",
                      [&]() { m_out->enable_polarisation(); } );
  m_store_polarisation = true;
}

void G4MCPLWriter::EnableUniversalWeight(G4double w)
{
  if ( m_out )
    G4MCPLWriter_try( "G4MCPLWriter::EnableUniversalWeight()",
                      [&]() { m_out->enable_universal_weight( w ); } );
}

void G4MCPLWriter::Initialize( G4HCofThisEvent* hce )
{
  //Called at the start of each event, after its primary particles are
  //generated:
  DecideUserFlags();
  const G4Event * evt = G4EventManager::GetEventManager()->GetConstCurrentEvent();
  if ( evt ) {
    ++m_nevts;
    //The weight of a primary particle is the product of the weights of its
    //vertex and of the particle itself. Only the primary particles of the
    //vertices are counted, not their pre-assigned daughters:
    for ( G4int i = 0; i < evt->GetNumberOfPrimaryVertex(); ++i ) {
      const G4PrimaryVertex * vtx = evt->GetPrimaryVertex(i);
      for ( const G4PrimaryParticle* pp = vtx->GetPrimary(); pp; pp = pp->GetNext() )
        m_sumweights += vtx->GetWeight() * pp->GetWeight();
    }
  }
  InitializeEvent( hce );
}

void G4MCPLWriter::DecideUserFlags()
{
  //Decided at the first event or particle rather than in the constructor,
  //where the virtual UserFlagsDescription of derived classes can not be called
  //(the header is written with the first particle, so it can still be
  //changed). Deciding at the first event also gives files without particles
  //the same header as the others:
  if ( m_userflags_decided )
    return;
  m_userflags_decided = true;
  G4String ufdescr = UserFlagsDescription();
  if (!ufdescr.empty()) {
    m_store_userflags = true;
    if ( m_out ) {
      std::stringstream tmp;
      tmp << "UserFlagDescription: "<<ufdescr;
      G4MCPLWriter_try( "G4MCPLWriter::DecideUserFlags()", [&]()
      {
        m_out->add_comment( tmp.str() );
        m_out->enable_userflags();
      } );
    }
  }
}

void G4MCPLWriter::Store( const G4Step * step, const G4StepPoint* pt )
{
  DecideUserFlags();
  if ( !m_out )
    return;//(not expected: the master thread simulates no events)
  G4Track * trk = step->GetTrack();
  const G4DynamicParticle * dynpar = trk->GetDynamicParticle();
  std::int32_t pdgcode = dynpar->GetPDGcode();
  if ( pdgcode == -22 || ( !pdgcode && dynpar->GetParticleDefinition()->GetParticleName()=="opticalphoton" ) ) {
    pdgcode=22;//store optical photons as regular photons (Geant4 10.6 and later encode them as -22)
  }

  const G4ThreeVector& pos = pt->GetPosition();
  G4ThreeVector dir = pt->GetMomentumDirection();
  G4double dm2 = dir.mag2();
  if (fabs(dm2-1.0)>1.0e-12) {
    if (!dm2) {
      if (pt->GetKineticEnergy()) {
        //inconsistent
        G4Exception("G4MCPLWriter::Store()", "G4MCPLWriter01",
                    JustWarning, "Captured particle has no momentum-direction but eKin>0. Choosing momdir (0,0,1).");
      }
      //arguably consistent if ekin=0, but we should in any case only put unit
      //directional vectors in mcpl:
      dir.set( 0.0, 0.0, 1.0 );
    } else {
      //fix normalisation:
      dir *= 1.0/sqrt(dm2);
    }
  }

  G4MCPLWriter_try( "G4MCPLWriter::Store()", [&]()
  {
    mcpl::OutParticle p = m_out->new_particle();
    p.set_pdgcode( pdgcode );
    p.set_time( pt->GetGlobalTime() / CLHEP::millisecond );
    p.set_weight( pt->GetWeight() );
    p.set_ekin( pt->GetKineticEnergy() / CLHEP::MeV );
    p.set_position( pos.x() / CLHEP::cm, pos.y() / CLHEP::cm, pos.z() / CLHEP::cm );
    p.set_direction( dir.x(), dir.y(), dir.z() );
    if (m_store_polarisation) {
      const G4ThreeVector& pol = pt->GetPolarization();
      p.set_polarisation( pol.x(), pol.y(), pol.z() );
    }
    if (m_store_userflags)
      p.set_userflags( UserFlags(step) );
    m_out->add( p );
  } );
}

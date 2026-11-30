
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

#include "MCPLGeant4/MCPLG4InputMgr.hh"
#include "G4Event.hh"
#include "G4IonTable.hh"
#include "G4ParticleGun.hh"
#include "G4ParticleTable.hh"
#include "G4PrimaryVertex.hh"
#include "G4Run.hh"
#include "G4RunManager.hh"
#include "G4StateManager.hh"
#include "G4SystemOfUnits.hh"
#include "G4Threading.hh"
#include "G4ios.hh"
#include <atomic>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <vector>

namespace {

  //The particle definitions of PDG codes (nullptr for codes unknown to
  //Geant4), with the last few codes looked up kept in a small array in front
  //of a map, so that most lookups are fast:
  class PDGLookup {
  public:
    G4ParticleDefinition * Get( std::int32_t pdgcode, const char * pdgzeroname )
    {
      for ( unsigned i = 0; i < m_n; ++i )
        if ( m_codes[i] == pdgcode )
          return m_defs[i];
      G4ParticleDefinition * pd;
      auto it = m_map.find( pdgcode );
      if ( it != m_map.end() ) {
        pd = it->second;
      } else {
        pd = Lookup( pdgcode, pdgzeroname );
        m_map[pdgcode] = pd;
      }
      m_codes[m_next] = pdgcode;
      m_defs[m_next] = pd;
      m_next = ( m_next + 1 ) % nrecent;
      if ( m_n < nrecent )
        ++m_n;
      return pd;
    }
  private:
    static G4ParticleDefinition * Lookup( std::int32_t pdgcode, const char * pdgzeroname )
    {
      if ( pdgcode == 0 ) {
        auto pd = G4ParticleTable::GetParticleTable()->FindParticle( pdgzeroname );
        if ( !pd ) {
          std::ostringstream cmt;
          cmt << "The particle \"" << pdgzeroname << "\" requested for particles"
              << " with PDG code 0 is not defined (it must be defined by the"
              << " physics list).";
          G4Exception( "MCPLG4InputMgr", "MCPLG4InputMgr08", FatalException,
                       cmt.str().c_str() );
        }
        return pd;
      }
      auto pd = G4ParticleTable::GetParticleTable()->FindParticle( pdgcode );
      if ( !pd && pdgcode / 100000000 == 10 ) {
        //Not in the particle table and of the form 10xxxxxxxx, so look for
        //an ion:
        pd = G4IonTable::GetIonTable()->GetIon( pdgcode );
      }
      return pd;
    }
    static constexpr unsigned nrecent = 5;
    std::int32_t m_codes[nrecent] = {};
    G4ParticleDefinition * m_defs[nrecent] = {};
    unsigned m_n = 0;
    unsigned m_next = 0;
    std::map<std::int32_t,G4ParticleDefinition*> m_map;
  };

  //Warnings about ignored particles, of which at most 100 are printed (the
  //total is printed at the end):
  class LimitedWarning {
  public:
    LimitedWarning( const char * code, const char * what )
      : m_code(code), m_what(what) {}
    void Warn( const std::string& msg )
    {
      if ( ++m_count > 100 )
        return;
      G4Exception( "MCPLG4InputMgr", m_code, JustWarning, msg.c_str() );
      if ( m_count == 100 ) {
        std::ostringstream cmt;
        cmt << "Limit reached. Suppressing further warnings regarding " << m_what << ".";
        G4Exception( "MCPLG4InputMgr", m_code, JustWarning, cmt.str().c_str() );
      }
    }
    void PrintTotal() const
    {
      if ( !m_count )
        return;
      std::ostringstream cmt;
      cmt << "Ignored a total of " << m_count << " particles in the input file"
          << " due to " << m_what << ".";
      G4Exception( "MCPLG4InputMgr", m_code, JustWarning, cmt.str().c_str() );
    }
  private:
    const char * m_code;
    const char * m_what;
    std::uint64_t m_count = 0;
  };

  [[noreturn]] void MCPLG4InputMgr_fatal( const char * code, const std::string& msg )
  {
    G4Exception( "MCPLG4InputMgr", code, FatalException, msg.c_str() );
    std::terminate();//(not reached, since FatalException aborts)
  }

  //The number of particles in a range of a file with nparticles particles:
  std::uint64_t MCPLG4InputMgr_rangesize( std::uint64_t nparticles,
                                          std::uint64_t skip, std::uint64_t limit )
  {
    const std::uint64_t n = ( skip < nparticles ? nparticles - skip : 0 );
    return ( n < limit ? n : limit );
  }

}

//The state shared by an MCPLG4InputMgr and all its generators. It reads the
//particle range of the input file in order, and keeps the particles used by
//events which have not yet asked for them (the k-th particle which is not
//ignored is the one of event number k, counting from the first event of the
//first run). It never reads beyond the end of the range.
class MCPLG4InputMgr::Impl {
public:
  enum class Status { Particle, LastParticle, NoMoreParticles, NoParticlesAtAll };

  //A particle which is used, as kept for its event (in Geant4 units):
  struct Entry {
    std::int32_t pdgcode = 0;
    G4ThreeVector position;
    G4ThreeVector direction;
    G4ThreeVector polarisation;
    G4double ekin = 0.0;
    G4double time = 0.0;
    G4double weight = 0.0;
    std::uint32_t userflags = 0;
    std::unique_ptr<std::uint8_t[]> userdata;//only if needed by the modifier
  };

  Impl( const G4String& filename )
    : m_filename( filename ),
      m_hdrfile( OpenFile( filename ) ),
      m_udsize( m_hdrfile.userdata_size() )
  {
  }

  ~Impl()
  {
    m_warn_weight.PrintTotal();
    m_warn_pdgzero.PrintTotal();
    m_warn_unknown.PrintTotal();
  }

  void CheckNotLocked( const char * fctname ) const
  {
    if ( m_locked.load() ) {
      std::ostringstream cmt;
      cmt << "MCPLG4InputMgr::" << fctname << "() must be called before"
          << " CreateGenerator() and NumberOfEvents().";
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr02", cmt.str() );
    }
  }
  void Lock() { m_locked.store( true ); }

  const char * PDGZeroName() const
  {
    return ( m_pdgzero == PDGCodeZero::ChargedGeantino ? "chargedgeantino"
             : "geantino" );
  }

  //Settings (only changed before Lock()):
  G4String m_filename;
  std::uint64_t m_skip = 0;
  std::uint64_t m_limit = UINT64_MAX;
  Filter m_filter;
  Modifier m_modifier;
  PDGCodeZero m_pdgzero = PDGCodeZero::Ignore;

  const mcpl::MCPLFile& HeaderFile() const { return m_hdrfile; }

  //The particle with the given event number in the given run (nevents is the
  //number of events requested for the run):
  Status Get( G4int runid, G4int eventid, G4int nevents, Entry& entry )
  {
    std::lock_guard<std::mutex> lock( m_mutex );
    try {
      if ( !m_file ) {
        m_file.emplace( m_filename.c_str() );
        m_rangesize = MCPLG4InputMgr_rangesize( m_file->nparticles(), m_skip, m_limit );
        if ( m_skip && m_rangesize )
          m_file->seek( m_skip );
      }
      if ( !m_haverun || runid != m_runid ) {
        //Each run continues where the previous run stopped:
        m_haverun = true;
        m_runid = runid;
        m_runoffset = m_nused;
        WarnIfTooManyEvents( nevents );
      }
      const std::uint64_t k = m_runoffset + static_cast<std::uint64_t>( eventid < 0 ? 0 : eventid );
      //Read until particle k+1 (to know whether k is the last one):
      while ( !m_eof && m_naccepted <= k + 1 ) {
        if ( m_nread >= m_rangesize ) {
          m_eof = true;
          break;
        }
        mcpl::Particle p = m_file->read();
        ++m_nread;
        if ( !p ) {
          m_eof = true;
          break;
        }
        G4ParticleDefinition * pd = Accept( p, m_pdg, true );
        if ( !pd )
          continue;
        Entry e;
        e.pdgcode = p.pdgcode();
        e.position = G4ThreeVector( p.x(), p.y(), p.z() ) * CLHEP::cm;
        e.direction = G4ThreeVector( p.ux(), p.uy(), p.uz() );
        e.polarisation = G4ThreeVector( p.polx(), p.poly(), p.polz() );
        e.ekin = p.ekin() * CLHEP::MeV;
        e.time = p.time() * CLHEP::millisecond;
        e.weight = p.weight();
        e.userflags = p.userflags();
        if ( m_modifier && p.userdata_size() ) {
          e.userdata = TakeBlock();
          std::memcpy( e.userdata.get(), p.raw_userdata(), m_udsize );
        }
        m_buffer[m_naccepted++] = std::move( e );
      }
    } catch ( std::exception& e ) {
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr14", e.what() );
    }
    const std::uint64_t k = m_runoffset + static_cast<std::uint64_t>( eventid < 0 ? 0 : eventid );
    if ( k >= m_naccepted )
      return m_naccepted ? Status::NoMoreParticles : Status::NoParticlesAtAll;
    auto it = m_buffer.find( k );
    if ( it == m_buffer.end() )
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr10", "The particle for the event was already"
                            " used (event numbers are used twice)." );
    entry = std::move( it->second );
    m_buffer.erase( it );
    if ( k + 1 > m_nused )
      m_nused = k + 1;
    return ( m_eof && k + 1 >= m_naccepted ) ? Status::LastParticle : Status::Particle;
  }

  //Gives back a block of per-particle userdata after the modifier used it:
  void ReturnBlock( std::unique_ptr<std::uint8_t[]> block )
  {
    if ( !block )
      return;
    std::lock_guard<std::mutex> lock( m_mutex );
    m_blocks.push_back( std::move( block ) );
  }

  G4int NumberOfEvents()
  {
    const auto state = G4StateManager::GetStateManager()->GetCurrentState();
    if ( state != G4State_Idle )
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr11", "MCPLG4InputMgr::NumberOfEvents() must be"
                            " called after the run manager is initialised, and not"
                            " during a run." );
    Lock();
    std::lock_guard<std::mutex> lock( m_mutex );
    if ( !m_counted ) {
      //The counting pass, with its own reading of the input file and without
      //warnings (those come in the run):
      try {
        mcpl::MCPLFile f( m_filename.c_str() );
        const std::uint64_t n = MCPLG4InputMgr_rangesize( f.nparticles(), m_skip, m_limit );
        if ( m_skip && n )
          f.seek( m_skip );
        PDGLookup pdg;
        for ( std::uint64_t i = 0; i < n; ++i ) {
          mcpl::Particle p = f.read();
          if ( !p )
            break;
          if ( Accept( p, pdg, false ) )
            ++m_total;
        }
      } catch ( std::exception& e ) {
        MCPLG4InputMgr_fatal( "MCPLG4InputMgr14", e.what() );
      }
      m_counted = true;
    }
    const std::uint64_t nleft = ( m_total > m_nused ? m_total - m_nused : 0 );
    const std::uint64_t nmax = static_cast<std::uint64_t>( std::numeric_limits<G4int>::max() );
    if ( nleft > nmax ) {
      std::ostringstream cmt;
      cmt << "The input file has " << nleft << " particles to use, more than one"
          << " BeamOn can simulate (" << nmax << "). Split the input file over"
          << " several jobs with SetParticleRange(), or call BeamOn several times"
          << " with fewer events (each run continues in the input file where the"
          << " previous run stopped).";
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr12", cmt.str() );
    }
    return static_cast<G4int>( nleft );
  }

private:
  static mcpl::MCPLFile OpenFile( const G4String& filename )
  {
    try {
      return mcpl::MCPLFile( filename.c_str() );
    } catch ( std::exception& e ) {
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr14", e.what() );
    }
  }

  //The particle definition of a particle of the input file, or nullptr if
  //it is ignored (by the checks of its weight and PDG code, and by the
  //filter). Called with m_mutex locked:
  G4ParticleDefinition * Accept( const mcpl::Particle& p, PDGLookup& pdg, bool warn )
  {
    if ( !( p.weight() > 0.0 ) ) {
      if ( warn )
        m_warn_weight.Warn( "Ignoring particle in input with invalid weight." );
      return nullptr;
    }
    if ( p.pdgcode() == 0 && m_pdgzero == PDGCodeZero::Ignore ) {
      if ( warn )
        m_warn_pdgzero.Warn( "Ignoring particle in input with PDG code 0 (use"
                             " SetPDGCodeZero to inject such particles as geantinos)." );
      return nullptr;
    }
    G4ParticleDefinition * pd = pdg.Get( p.pdgcode(), PDGZeroName() );
    if ( !pd ) {
      if ( warn ) {
        std::ostringstream cmt;
        cmt << "Ignoring particle in input with untranslatable pdg code ("
            << p.pdgcode() << ").";
        m_warn_unknown.Warn( cmt.str() );
      }
      return nullptr;
    }
    if ( m_filter ) {
      Particle fp;
      fp.definition = pd;
      fp.position = G4ThreeVector( p.x(), p.y(), p.z() ) * CLHEP::cm;
      fp.direction = G4ThreeVector( p.ux(), p.uy(), p.uz() );
      fp.polarisation = G4ThreeVector( p.polx(), p.poly(), p.polz() );
      fp.ekin = p.ekin() * CLHEP::MeV;
      fp.time = p.time() * CLHEP::millisecond;
      fp.weight = p.weight();
      fp.userflags = p.userflags();
      SetUserdata( fp, p.raw_userdata(), p.userdata_size() );
      if ( !m_filter( fp ) )
        return nullptr;
    }
    return pd;
  }

  std::unique_ptr<std::uint8_t[]> TakeBlock()
  {
    if ( m_blocks.empty() )
      return std::unique_ptr<std::uint8_t[]>( new std::uint8_t[m_udsize] );
    auto b = std::move( m_blocks.back() );
    m_blocks.pop_back();
    return b;
  }

  void WarnIfTooManyEvents( G4int nevents )
  {
    //In multi-threaded runs, Geant4 goes through all requested events, also
    //those after the particles are used up (on the order of a second per
    //billion events):
    if ( !G4Threading::IsMultithreadedApplication() || nevents <= 0 )
      return;
    const std::uint64_t nleft = ( m_naccepted - m_nused ) + ( m_rangesize - m_nread );
    if ( static_cast<std::uint64_t>( nevents ) <= nleft + 100000000 )
      return;
    std::ostringstream cmt;
    cmt << "BeamOn was called with " << nevents << " events, but at most "
        << nleft << " particles are left to use in the input file. Geant4"
        << " goes through all requested events in multi-threaded runs, which"
        << " takes time. Use MCPLG4InputMgr::NumberOfEvents() to get the"
        << " number of events for BeamOn.";
    G4Exception( "MCPLG4InputMgr", "MCPLG4InputMgr13", JustWarning, cmt.str().c_str() );
  }

  std::atomic<bool> m_locked{ false };
  mcpl::MCPLFile m_hdrfile;//for UserdataField()
  std::uint32_t m_udsize;
  std::mutex m_mutex;
  //The reading of the run (with m_mutex locked):
  std::optional<mcpl::MCPLFile> m_file;
  std::uint64_t m_rangesize = 0;//the number of particles in the range
  std::uint64_t m_nread = 0;//the number of particles read in the range
  bool m_eof = false;
  std::uint64_t m_naccepted = 0;//the number of particles used so far
  std::map<std::uint64_t,Entry> m_buffer;//particles not yet asked for
  std::vector<std::unique_ptr<std::uint8_t[]>> m_blocks;//unused userdata blocks
  PDGLookup m_pdg;
  bool m_haverun = false;
  G4int m_runid = 0;
  std::uint64_t m_runoffset = 0;//the number of the particle of event 0 of the run
  std::uint64_t m_nused = 0;//one more than the highest particle number given out
  bool m_counted = false;
  std::uint64_t m_total = 0;//from the counting pass
  LimitedWarning m_warn_weight{ "MCPLG4InputMgr03", "invalid weights" };
  LimitedWarning m_warn_pdgzero{ "MCPLG4InputMgr04", "PDG code 0" };
  LimitedWarning m_warn_unknown{ "MCPLG4InputMgr05", "untranslatable pdg codes" };
};

class MCPLG4InputMgr::Generator : public G4VUserPrimaryGeneratorAction {
public:
  Generator( std::shared_ptr<Impl> impl ) : m_impl( std::move( impl ) ) {}

  void GeneratePrimaries( G4Event * evt ) override
  {
    auto rm = G4RunManager::GetRunManager();
    const G4Run * run = ( rm ? rm->GetCurrentRun() : nullptr );
    Impl::Entry e;
    auto status = m_impl->Get( ( run ? run->GetRunID() : 0 ), evt->GetEventID(),
                               ( run ? run->GetNumberOfEventToBeProcessed() : 0 ), e );
    if ( status == Impl::Status::NoParticlesAtAll ) {
      G4Exception( "MCPLG4InputMgr", "MCPLG4InputMgr01", RunMustBeAborted,
                   "Not a single suitable particle found in input file" );
      return;
    }
    if ( status == Impl::Status::NoMoreParticles ) {
      //Only in multi-threaded runs, or when a new run is started after the
      //particles were used up:
      G4cout << "MCPLG4InputMgr: No more particles to use from the input file"
             << " for this event, which is simulated without particles."
             << " Requesting soft abort of run." << G4endl;
      if ( rm )
        rm->AbortRun( true );//soft abort
      return;
    }

    //The particle definition is looked up in the thread of the event, which
    //Geant4 needs for ions:
    G4ParticleDefinition * pd = m_pdg.Get( e.pdgcode, m_impl->PDGZeroName() );
    if ( !pd )
      MCPLG4InputMgr_fatal( "MCPLG4InputMgr09", "Particle definition not found in this thread." );
    Particle p;
    p.definition = pd;
    p.position = e.position;
    p.direction = e.direction;
    p.polarisation = e.polarisation;
    p.ekin = e.ekin;
    p.time = e.time;
    p.weight = e.weight;
    p.userflags = e.userflags;
    if ( m_impl->m_modifier ) {
      SetUserdata( p, e.userdata.get(), ( e.userdata ? m_impl->HeaderFile().userdata_size() : 0 ) );
      try {
        m_impl->m_modifier( p );
      } catch ( std::exception& ex ) {
        MCPLG4InputMgr_fatal( "MCPLG4InputMgr14", ex.what() );
      }
      m_impl->ReturnBlock( std::move( e.userdata ) );
    }

    m_gun.SetParticleDefinition( pd );
    m_gun.SetParticleMomentumDirection( p.direction );
    m_gun.SetParticlePosition( p.position );
    m_gun.SetParticleEnergy( p.ekin );
    m_gun.SetParticleTime( p.time );
    m_gun.SetParticlePolarization( p.polarisation );
    const G4int ivertex = evt->GetNumberOfPrimaryVertex();
    m_gun.GeneratePrimaryVertex( evt );
    if ( p.weight != 1.0 )
      evt->GetPrimaryVertex( ivertex )->SetWeight( p.weight );

    if ( status == Impl::Status::LastParticle ) {
      G4cout << "MCPLG4InputMgr: No more particles to use from the input file"
             << " after this event. Requesting soft abort of run." << G4endl;
      if ( rm )
        rm->AbortRun( true );//soft abort
    }
  }

private:
  std::shared_ptr<Impl> m_impl;
  G4ParticleGun m_gun{ 1 };
  PDGLookup m_pdg;//(for the thread of the generator)
};

MCPLG4InputMgr::MCPLG4InputMgr( const G4String& inputFile )
  : m_impl( std::make_shared<Impl>( inputFile ) )
{
}

void MCPLG4InputMgr::SetParticleRange( std::uint64_t skip, std::uint64_t limit )
{
  m_impl->CheckNotLocked( "SetParticleRange" );
  m_impl->m_skip = skip;
  m_impl->m_limit = limit;
}

void MCPLG4InputMgr::SetFilter( Filter filter )
{
  m_impl->CheckNotLocked( "SetFilter" );
  m_impl->m_filter = std::move( filter );
}

void MCPLG4InputMgr::SetModifier( Modifier modifier )
{
  m_impl->CheckNotLocked( "SetModifier" );
  m_impl->m_modifier = std::move( modifier );
}

void MCPLG4InputMgr::SetPDGCodeZero( PDGCodeZero v )
{
  m_impl->CheckNotLocked( "SetPDGCodeZero" );
  m_impl->m_pdgzero = v;
}

G4VUserPrimaryGeneratorAction * MCPLG4InputMgr::CreateGenerator() const
{
  m_impl->Lock();
  return new Generator( m_impl );
}

G4int MCPLG4InputMgr::NumberOfEvents() const
{
  return m_impl->NumberOfEvents();
}

const mcpl::MCPLFile& MCPLG4InputMgr::HeaderFile() const
{
  return m_impl->HeaderFile();
}

void MCPLG4InputMgr::UserdataError()
{
  MCPLG4InputMgr_fatal( "MCPLG4InputMgr15", "The per-particle userdata of the particle"
                        " is missing, or too short for the userdata field." );
}

void MCPLG4InputMgr::SetUserdata( Particle& p, const std::uint8_t * ud,
                                  std::uint32_t udsize )
{
  p.m_userdata = ud;
  p.m_userdata_size = ( ud ? udsize : 0 );
}

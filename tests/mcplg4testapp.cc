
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

//Test application for the G4MCPLWriter and MCPLG4InputMgr classes, used by
//run_tests.py. All settings are given as key=value arguments, see the Settings
//class below.

#include "MCPLGeant4/MCPLG4InputMgr.hh"
#include "MCPLGeant4/G4MCPLWriter.hh"
#include "G4BaryonConstructor.hh"
#include "G4BosonConstructor.hh"
#include "G4Box.hh"
#include "G4Event.hh"
#include "G4IonConstructor.hh"
#include "G4IonTable.hh"
#include "G4LeptonConstructor.hh"
#include "G4MesonConstructor.hh"
#include "G4NistManager.hh"
#include "G4PVPlacement.hh"
#include "G4ParticleGun.hh"
#include "G4ParticleTable.hh"
#include "G4PhysListFactory.hh"
#include "G4PrimaryVertex.hh"
#include "G4Run.hh"
#include "G4RunManager.hh"
#include "G4RunManagerFactory.hh"
#include "G4SDManager.hh"
#include "G4ShortLivedConstructor.hh"
#include "G4SystemOfUnits.hh"
#include "G4UserEventAction.hh"
#include "G4VUserActionInitialization.hh"
#include "G4VUserDetectorConstruction.hh"
#include "G4VUserPhysicsList.hh"
#include "G4VUserPrimaryGeneratorAction.hh"
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  //A writer which is not registered with the G4SDManager must be deleted by
  //the application, after the run manager:
  G4MCPLWriter * g_unregistered_writer = nullptr;

  struct Settings {
    std::map<std::string,std::string> values = {
      { "mode", "write" },          //write or read
      { "rm", "serial" },           //run manager: serial, mt, or tasking
      { "threads", "2" },           //number of threads (for mt and tasking)
      { "physics", "transport" },   //transport (no interactions) or a
                                    //reference physics list like QGSP_BERT
      { "target", "0" },            //1: 20cm of lead before the detector
      //For mode=write (gun at z=-10cm, detector at z=30..50cm):
      { "out", "out" },             //name of the output file
      { "writer", "default" },      //default, userflags (stores the track ID),
                                    //poststep (stores the post-step points
                                    //and does not kill the particles), or hook
                                    //(prints a line in InitializeEvent)
      { "sdname", "" },             //name of the sensitive detector
      { "particles", "neutron" },   //comma-separated, used in turn per event
                                    //(ions as ion_Z_A)
      { "nprimaries", "1" },        //primary particles per event
      { "energy", "1" },            //MeV
      { "direction", "0,0,1" },
      { "polarisation", "0,0,0" },
      { "weight", "1" },            //weight of the primary vertex
      { "daughters", "0" },         //1: give each primary particle a
                                    //pre-assigned daughter (a gamma)
      { "nevts", "10" },
      { "nruns", "1" },             //number of runs (of nevts events each)
      { "register", "1" },          //0: not registered with the G4SDManager
      { "inactive", "0" },          //1: deactivated before the first run
      { "inactivate_after", "0" },  //non-zero: deactivated after that many
                                    //events
      { "doubleprec", "0" },        //1: EnableDoublePrecision
      { "storepol", "0" },          //1: EnablePolarisation
      { "uniweight", "0" },         //non-zero: EnableUniversalWeight
      { "comment", "" },            //AddComment
      { "blob", "" },               //AddData, as key:value
      { "removefile", "" },         //a file to remove after the runs
      //For mode=read:
      { "in", "" },                 //name of the input file
      { "generator", "default" },   //default, noneutrons (a filter ignoring
                                    //neutrons), modify (a modifier shifting z
                                    //by 1cm and time by 1ms, and doubling the
                                    //weights), udfilter (a filter using only
                                    //particles with userdata field
                                    //temperature>300), or udmodify (a modifier
                                    //setting the weights to the userdata field
                                    //origin, and adding 1 if userflags is 1)
      { "pdgzero", "default" },     //default, ignore, geantino, or
                                    //chargedgeantino
      { "late", "0" },              //1: call SetPDGCodeZero after the run
      { "readevts", "max" },        //events per run (max: the largest possible,
                                    //count: NumberOfEvents)
      { "skip", "" },               //SetParticleRange (if skip or limit is set)
      { "limit", "" },
    };
    Settings( int argc, char** argv )
    {
      for ( int i = 1; i < argc; ++i ) {
        std::string a( argv[i] );
        auto eq = a.find('=');
        if ( eq == std::string::npos || !values.count( a.substr(0,eq) ) )
          throw std::runtime_error( "invalid argument: " + a );
        values[a.substr(0,eq)] = a.substr(eq+1);
      }
    }
    const std::string& str( const std::string& k ) const { return values.at(k); }
    double dbl( const std::string& k ) const { return std::stod( values.at(k) ); }
    bool flag( const std::string& k ) const { return values.at(k) == "1"; }
    std::vector<std::string> list( const std::string& k, char sep = ',' ) const
    {
      std::vector<std::string> res;
      std::stringstream ss( values.at(k) );
      for ( std::string e; std::getline( ss, e, sep ); )
        res.push_back( e );
      return res;
    }
    G4ThreeVector vec( const std::string& k ) const
    {
      auto v = list( k );
      if ( v.size() != 3 )
        throw std::runtime_error( "invalid vector: " + values.at(k) );
      return G4ThreeVector( std::stod(v[0]), std::stod(v[1]), std::stod(v[2]) );
    }
  };

  class TransportOnlyPhysics : public G4VUserPhysicsList {
  public:
    void ConstructParticle() override
    {
      G4BosonConstructor::ConstructParticle();
      G4LeptonConstructor::ConstructParticle();
      G4MesonConstructor::ConstructParticle();
      G4BaryonConstructor::ConstructParticle();
      G4IonConstructor::ConstructParticle();
      G4ShortLivedConstructor::ConstructParticle();
    }
    void ConstructProcess() override { AddTransportation(); }
  };

  class UserFlagsWriter : public G4MCPLWriter {
  public:
    using G4MCPLWriter::G4MCPLWriter;
    G4String UserFlagsDescription() const override { return "Track ID"; }
    uint32_t UserFlags( const G4Step* step ) const override
    {
      return (uint32_t)step->GetTrack()->GetTrackID();
    }
  };

  class HookWriter : public G4MCPLWriter {
  public:
    using G4MCPLWriter::G4MCPLWriter;
    void InitializeEvent( G4HCofThisEvent* ) override { G4cout << "HOOK CALLED" << G4endl; }
  };

  class PostStepWriter : public G4MCPLWriter {
  public:
    using G4MCPLWriter::G4MCPLWriter;
    G4bool ProcessHits( G4Step* step, G4TouchableHistory* ) override
    {
      StorePostStep( step );
      return true;
    }
  };

  //Vacuum world, with a sensitive detector at z = 30..50cm and optionally a
  //lead target at z = 0..20cm:
  class Geometry : public G4VUserDetectorConstruction {
  public:
    Geometry( const Settings& s ) : m_s(s) {}
    G4VPhysicalVolume* Construct() override
    {
      auto nist = G4NistManager::Instance();
      auto vacuum = nist->FindOrBuildMaterial("G4_Galactic");
      auto lead = nist->FindOrBuildMaterial("G4_Pb");
      auto world = new G4LogicalVolume( new G4Box("World",1*m,1*m,1*m), vacuum, "World" );
      auto world_phys = new G4PVPlacement( nullptr, G4ThreeVector(), world, "World", nullptr, false, 0 );
      if ( m_s.flag("target") ) {
        auto target = new G4LogicalVolume( new G4Box("Target",1*m,1*m,10*cm), lead, "Target" );
        new G4PVPlacement( nullptr, G4ThreeVector(0,0,10*cm), target, "Target", world, false, 0 );
      }
      m_detector = new G4LogicalVolume( new G4Box("Detector",1*m,1*m,10*cm), vacuum, "Detector" );
      new G4PVPlacement( nullptr, G4ThreeVector(0,0,40*cm), m_detector, "Detector", world, false, 0 );
      return world_phys;
    }
    void ConstructSDandField() override
    {
      if ( m_s.str("mode") != "write" )
        return;
      const std::string& out = m_s.str("out");
      const std::string& wr = m_s.str("writer");
      const std::string sdname = ( m_s.str("sdname").empty() ? "G4MCPLWriter" : m_s.str("sdname") );
      G4MCPLWriter * w = nullptr;
      if ( wr == "default" )
        w = new G4MCPLWriter( out, sdname );
      else if ( wr == "userflags" )
        w = new UserFlagsWriter( out, sdname );
      else if ( wr == "poststep" )
        w = new PostStepWriter( out, sdname );
      else if ( wr == "hook" )
        w = new HookWriter( out, sdname );
      else
        throw std::runtime_error( "invalid writer: " + wr );
      if ( m_s.flag("doubleprec") )
        w->EnableDoublePrecision();
      if ( m_s.flag("storepol") )
        w->EnablePolarisation();
      if ( m_s.dbl("uniweight") != 0.0 )
        w->EnableUniversalWeight( m_s.dbl("uniweight") );
      if ( !m_s.str("comment").empty() )
        w->AddComment( m_s.str("comment") );
      if ( !m_s.str("blob").empty() ) {
        const std::string& b = m_s.str("blob");
        auto colon = b.find(':');
        const std::string data = b.substr( colon + 1 );
        w->AddData( b.substr( 0, colon ), data.size(), data.c_str() );
      }
      if ( m_s.flag("register") )
        G4SDManager::GetSDMpointer()->AddNewDetector( w );
      else
        g_unregistered_writer = w;
      m_detector->SetSensitiveDetector( w );
      if ( m_s.flag("inactive") )
        w->Activate( false );
    }
  private:
    const Settings& m_s;
    G4LogicalVolume * m_detector = nullptr;
  };

  G4ParticleDefinition * findParticle( const std::string& name )
  {
    if ( name.rfind( "ion_", 0 ) == 0 ) {
      std::stringstream ss( name.substr(4) );
      std::string z, a;
      std::getline( ss, z, '_' );
      std::getline( ss, a, '_' );
      return G4IonTable::GetIonTable()->GetIon( std::stoi(z), std::stoi(a), 0.0 );
    }
    auto pd = G4ParticleTable::GetParticleTable()->FindParticle( name );
    if ( !pd )
      throw std::runtime_error( "unknown particle: " + name );
    return pd;
  }

  class Gun : public G4VUserPrimaryGeneratorAction {
  public:
    Gun( const Settings& s )
      : m_gun( (G4int)s.dbl("nprimaries") ), m_names( s.list("particles") ),
        m_weight( s.dbl("weight") ), m_daughters( s.flag("daughters") )
    {
      m_gun.SetParticleEnergy( s.dbl("energy") * MeV );
      m_gun.SetParticlePosition( G4ThreeVector( 0, 0, -10*cm ) );
      m_gun.SetParticleMomentumDirection( s.vec("direction") );
      m_pol = s.vec("polarisation");
    }
    void GeneratePrimaries( G4Event* evt ) override
    {
      m_gun.SetParticleDefinition( findParticle( m_names.at( m_ievt++ % m_names.size() ) ) );
      m_gun.SetParticlePolarization( m_pol );
      m_gun.GeneratePrimaryVertex( evt );
      if ( m_weight != 1.0 )
        evt->GetPrimaryVertex(0)->SetWeight( m_weight );
      if ( m_daughters ) {
        auto gamma = findParticle( "gamma" );
        for ( auto pp = evt->GetPrimaryVertex(0)->GetPrimary(); pp; pp = pp->GetNext() )
          pp->SetDaughter( new G4PrimaryParticle( gamma, 0.0, 0.0, 1.0*keV ) );
      }
    }
  private:
    G4ParticleGun m_gun;
    std::vector<std::string> m_names;
    double m_weight;
    bool m_daughters;
    G4ThreeVector m_pol;
    std::size_t m_ievt = 0;
  };

  //Deactivates all sensitive detectors after the given number of events:
  class Deactivate : public G4UserEventAction {
  public:
    Deactivate( int n ) : m_n(n) {}
    void EndOfEventAction( const G4Event* ) override
    {
      if ( ++m_nevts == m_n )
        G4SDManager::GetSDMpointer()->Activate( "/", false );
    }
  private:
    int m_n;
    int m_nevts = 0;
  };

  //Prints the primary particles of each event, for checks of MCPLG4InputMgr
  //(in the units of MCPL files):
  class PrintPrimaries : public G4UserEventAction {
  public:
    void BeginOfEventAction( const G4Event* evt ) override
    {
      for ( G4int i = 0; i < evt->GetNumberOfPrimaryVertex(); ++i ) {
        const G4PrimaryVertex * vtx = evt->GetPrimaryVertex(i);
        for ( auto pp = vtx->GetPrimary(); pp; pp = pp->GetNext() ) {
          const G4ThreeVector dir = pp->GetMomentumDirection();
          const G4ThreeVector pol = pp->GetPolarization();
          G4cout << std::setprecision(17)
                 << "PRIMARY " << pp->GetParticleDefinition()->GetParticleName()
                 << " pdgcode=" << pp->GetPDGcode()
                 << " x=" << vtx->GetX0()/cm << " y=" << vtx->GetY0()/cm
                 << " z=" << vtx->GetZ0()/cm
                 << " ux=" << dir.x() << " uy=" << dir.y() << " uz=" << dir.z()
                 << " ekin=" << pp->GetKineticEnergy()/MeV
                 << " time=" << vtx->GetT0()/ms
                 << " weight=" << vtx->GetWeight() * pp->GetWeight()
                 << " polx=" << pol.x() << " poly=" << pol.y() << " polz=" << pol.z()
                 << " run=" << G4RunManager::GetRunManager()->GetCurrentRun()->GetRunID()
                 << " event=" << evt->GetEventID()
                 << G4endl;
        }
      }
    }
  };

  std::uint64_t RangeSkip( const Settings& s )
  {
    return s.str("skip").empty() ? 0 : std::stoull( s.str("skip") );
  }

  std::uint64_t RangeLimit( const Settings& s )
  {
    return s.str("limit").empty() ? UINT64_MAX : std::stoull( s.str("limit") );
  }

  //The MCPLG4InputMgr of mode=read, set up from the settings:
  std::unique_ptr<MCPLG4InputMgr> g_inputmgr;
  void SetupInputMgr( const Settings& s )
  {
    g_inputmgr = std::make_unique<MCPLG4InputMgr>( s.str("in") );
    MCPLG4InputMgr& mgr = *g_inputmgr;
    const std::string& gen = s.str("generator");
    if ( gen == "noneutrons" ) {
      mgr.SetFilter( []( const MCPLG4InputMgr::Particle& p )
                     { return p.definition->GetPDGEncoding() != 2112; } );
    } else if ( gen == "modify" ) {
      mgr.SetModifier( []( MCPLG4InputMgr::Particle& p )
                       {
                         p.position += G4ThreeVector( 0, 0, 1*cm );
                         p.time += 1*ms;
                         p.weight *= 2.0;
                       } );
    } else if ( gen == "udfilter" ) {
      auto temperature = mgr.UserdataField<float>( "temperature" );
      mgr.SetFilter( [temperature]( const MCPLG4InputMgr::Particle& p )
                     { return p.Userdata( temperature ) > 300.0f; } );
    } else if ( gen == "udmodify" ) {
      auto origin = mgr.UserdataField<std::uint32_t>( "origin" );
      mgr.SetModifier( [origin]( MCPLG4InputMgr::Particle& p )
                       {
                         p.weight = p.Userdata( origin ) + ( p.userflags == 1 ? 1.0 : 0.0 );
                       } );
    } else if ( gen != "default" ) {
      throw std::runtime_error( "invalid generator: " + gen );
    }
    const std::string& pdgzero = s.str("pdgzero");
    if ( pdgzero == "ignore" )
      mgr.SetPDGCodeZero( MCPLG4InputMgr::PDGCodeZero::Ignore );
    else if ( pdgzero == "geantino" )
      mgr.SetPDGCodeZero( MCPLG4InputMgr::PDGCodeZero::Geantino );
    else if ( pdgzero == "chargedgeantino" )
      mgr.SetPDGCodeZero( MCPLG4InputMgr::PDGCodeZero::ChargedGeantino );
    else if ( pdgzero != "default" )
      throw std::runtime_error( "invalid pdgzero: " + pdgzero );
    if ( !s.str("skip").empty() || !s.str("limit").empty() )
      mgr.SetParticleRange( RangeSkip( s ), RangeLimit( s ) );
  }

  //The user actions, created in each worker thread in multi-threaded runs (and
  //once in single-threaded runs):
  class Actions : public G4VUserActionInitialization {
  public:
    Actions( const Settings& s ) : m_s(s) {}
    void Build() const override
    {
      if ( m_s.str("mode") == "write" ) {
        SetUserAction( new Gun( m_s ) );
        if ( m_s.dbl("inactivate_after") != 0.0 )
          SetUserAction( new Deactivate( (int)m_s.dbl("inactivate_after") ) );
        return;
      }
      SetUserAction( g_inputmgr->CreateGenerator() );
      SetUserAction( new PrintPrimaries );
    }
  private:
    const Settings& m_s;
  };

}

int main( int argc, char** argv )
{
  const Settings s( argc, argv );
  if ( s.str("mode") == "read" )
    SetupInputMgr( s );//(before the action initialization is set)
  CLHEP::HepRandom::setTheSeed( 123456 );
  std::unique_ptr<G4RunManager> rmptr;
  const std::string& rmtype = s.str("rm");
  if ( rmtype == "serial" )
    rmptr.reset( G4RunManagerFactory::CreateRunManager( G4RunManagerType::SerialOnly ) );
  else if ( rmtype == "mt" )
    rmptr.reset( G4RunManagerFactory::CreateRunManager( G4RunManagerType::MTOnly ) );
  else if ( rmtype == "tasking" )
    rmptr.reset( G4RunManagerFactory::CreateRunManager( G4RunManagerType::TaskingOnly ) );
  else
    throw std::runtime_error( "invalid rm: " + rmtype );
  G4RunManager& rm = *rmptr;
  if ( rmtype != "serial" )
    rm.SetNumberOfThreads( (G4int)s.dbl("threads") );
  rm.SetUserInitialization( new Geometry( s ) );
  if ( s.str("physics") == "transport" )
    rm.SetUserInitialization( new TransportOnlyPhysics );
  else
    rm.SetUserInitialization( G4PhysListFactory().GetReferencePhysList( s.str("physics") ) );
  if ( s.str("mode") != "write" && s.str("mode") != "read" )
    throw std::runtime_error( "invalid mode: " + s.str("mode") );
  rm.SetUserInitialization( new Actions( s ) );
  rm.Initialize();

  if ( s.str("mode") == "write" ) {
    for ( int i = 0; i < (int)s.dbl("nruns"); ++i )
      rm.BeamOn( (G4int)s.dbl("nevts") );
    if ( !s.str("removefile").empty() )
      std::remove( s.str("removefile").c_str() );
  } else {
    const std::string& readevts = s.str("readevts");
    for ( int i = 0; i < (int)s.dbl("nruns"); ++i ) {
      const G4int nevts = ( readevts == "max" ? std::numeric_limits<G4int>::max()
                            : readevts == "count" ? g_inputmgr->NumberOfEvents()
                            : (G4int)s.dbl("readevts") );
      G4cout << "BEAMON " << nevts << G4endl;
      rm.BeamOn( nevts );
    }
    if ( s.flag("late") )
      g_inputmgr->SetPDGCodeZero( MCPLG4InputMgr::PDGCodeZero::Geantino );
  }
  rmptr.reset();
  g_inputmgr.reset();
  delete g_unregistered_writer;
  return 0;
}
